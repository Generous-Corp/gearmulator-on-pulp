// pluginLib::Processor for the Pulp lane: the members processor.cpp gives the original plug-in lane, over the
// stand-in in shadow/jucePluginLib/processor.h. The bodies follow processor.cpp; what framework did is done
// here: channel pointers instead of AudioBuffer, SMidiEvent vectors instead of MidiBuffer, transport
// from the AudioBlock instead of the play head, a byte vector for state, the message-thread queue for
// the async update, and flush-to-zero for the block instead of ScopedNoDenormals.

#include "jucePluginLib/processor.h"
#include "jucePluginLib/processorDetail.h"

#include "jucePluginLib/dummydevice.h"
#include "jucePluginLib/types.h"

#include "pulpParameterHost.h"

#include "baseLib/binarystream.h"
#include "baseLib/filesystem.h"

#include "synthLib/deviceException.h"
#include "synthLib/midiToSysex.h"
#include "synthLib/os.h"
#include "synthLib/romLoader.h"
#include "synthLib/wavReader.h"
#include "synthLib/wavWriter.h"

#include "dsp56kBase/logging.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

#if defined(__aarch64__) || defined(_M_ARM64)
#	define GM_PULP_FTZ_ARM64 1
#	if defined(_MSC_VER) && !defined(__clang__)
#		include <intrin.h>
#		define GM_PULP_READ_FPCR(_v) (_v = static_cast<uint64_t>(_ReadStatusReg(ARM64_FPCR)))
#		define GM_PULP_WRITE_FPCR(_v) _WriteStatusReg(ARM64_FPCR, static_cast<__int64>(_v))
#	else
#		define GM_PULP_READ_FPCR(_v) __asm__ volatile("mrs %0, fpcr" : "=r"(_v))
#		define GM_PULP_WRITE_FPCR(_v) __asm__ volatile("msr fpcr, %0" : : "r"(_v))
#	endif
#elif defined(__SSE__) || defined(_M_X64)
#	include <xmmintrin.h>
#	define GM_PULP_FTZ_SSE 1
#endif

namespace pluginLib
{
	using namespace processorDetail;

	namespace
	{
		// flush denormals to zero for one block, restoring the caller's mode after
		class ScopedFlushToZero
		{
		public:
			ScopedFlushToZero()
			{
#if GM_PULP_FTZ_ARM64
				GM_PULP_READ_FPCR(m_saved);
				const uint64_t ftz = m_saved | (1ull << 24);
				GM_PULP_WRITE_FPCR(ftz);
#elif GM_PULP_FTZ_SSE
				m_saved = _mm_getcsr();
				_mm_setcsr(static_cast<unsigned>(m_saved) | 0x8040);	// FTZ | DAZ
#endif
			}
			~ScopedFlushToZero()
			{
#if GM_PULP_FTZ_ARM64
				GM_PULP_WRITE_FPCR(m_saved);
#elif GM_PULP_FTZ_SSE
				_mm_setcsr(static_cast<unsigned>(m_saved));
#endif
			}
		private:
			uint64_t m_saved = 0;
		};

		void writeWav16(const std::string& _path, const CaptureBuffer& _buffer, const int _frames, const int _channels, const double _sampleRate)
		{
			std::vector<int16_t> pcm;
			pcm.reserve(static_cast<size_t>(_frames) * static_cast<size_t>(_channels));
			for(int i = 0; i < _frames; ++i)
			{
				for(int ch = 0; ch < _channels; ++ch)
				{
					const float s = std::max(-1.0f, std::min(1.0f, _buffer.getReadPointer(ch)[i]));
					pcm.push_back(static_cast<int16_t>(s * 32767.0f));
				}
			}
			synthLib::WavWriter().write(_path, 16, false, _channels, static_cast<int>(_sampleRate), pcm);
		}
	}

	namespace
	{
		// deinterleave a WAV's samples into float channels in [-1, 1]
		bool toFloatChannels(std::vector<std::vector<float>>& _out, const synthLib::Data& _d)
		{
			if(!_d.data || !_d.channels || !_d.bitsPerSample)
				return false;
			const auto bytes = _d.bitsPerSample / 8;
			const auto frames = _d.dataByteSize / (bytes * _d.channels);
			_out.assign(_d.channels, std::vector<float>(frames));
			const auto* p = static_cast<const uint8_t*>(_d.data);
			for(size_t f = 0; f < frames; ++f)
			{
				for(uint32_t ch = 0; ch < _d.channels; ++ch, p += bytes)
				{
					float v;
					if(_d.isFloat && bytes == 4)		{ std::memcpy(&v, p, 4); }
					else if(!_d.isFloat && bytes == 2)	{ int16_t s; std::memcpy(&s, p, 2); v = static_cast<float>(s) / 32768.0f; }
					else if(!_d.isFloat && bytes == 3)	{ const int32_t s = static_cast<int32_t>((static_cast<uint32_t>(p[0]) << 8) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 24)) >> 8; v = static_cast<float>(s) / 8388608.0f; }
					else if(!_d.isFloat && bytes == 4)	{ int32_t s; std::memcpy(&s, p, 4); v = static_cast<float>(s) / 2147483648.0f; }
					else return false;
					_out[ch][f] = v;
				}
			}
			return true;
		}
	}

	void CaptureBuffer::setSize(const int _channels, const int _samples, const bool _keep, const bool _clear, bool)
	{
		m_data.resize(static_cast<size_t>(std::max(0, _channels)));
		for(auto& ch : m_data)
		{
			if(!_keep || _clear)
				ch.assign(static_cast<size_t>(std::max(0, _samples)), 0.0f);
			else
				ch.resize(static_cast<size_t>(std::max(0, _samples)), 0.0f);
		}
		m_samples = std::max(0, _samples);
	}

	void CaptureBuffer::clear()
	{
		for(auto& ch : m_data)
			std::fill(ch.begin(), ch.end(), 0.0f);
	}

	Processor::Processor(const BusesProperties& _busesProperties, Properties _properties)
		: m_parameterHost(std::make_unique<pulpPluginLib::PulpParameterHost>())
		, m_busesProperties(_busesProperties)
		, m_properties(std::move(_properties))
		, m_midiPorts(*this)
		, m_remoteSessionId(generateRemoteSessionId())
		, m_programName(g_defaultProgramName)
	{
		baseLib::filesystem::createDirectory(getPublicRomFolder());

		synthLib::RomLoader::addSearchPath(getPublicRomFolder());
		synthLib::RomLoader::addSearchPath(synthLib::getModulePath(true));
		synthLib::RomLoader::addSearchPath(synthLib::getModulePath(false));
	}

	Processor::~Processor()
	{
		// as upstream: closes MIDI input and waits for MIDI input calls under way before anything goes
		shutdown();
		destroyController();
		m_plugin.reset();
		m_device.reset();
	}

	void Processor::notifyHostStateChanged()
	{
		m_hostStateChangedPending = true;
	}

	void Processor::notifyHostProgramChanged()
	{
		m_hostDisplayUpdatePending = true;
	}

	synthLib::Plugin& Processor::getPlugin()
	{
		std::lock_guard<std::mutex> lock(m_deviceCreateMutex);

		if(m_plugin)
			return *m_plugin;

		try
		{
			m_device.reset(createDevice());
			m_deviceVoiceExpansion = m_voiceExpansion;
			if(!m_device->isValid())
				throw synthLib::DeviceException(synthLib::DeviceError::Unknown, "Device initialization failed");
		}
		catch(const synthLib::DeviceException& e)
		{
			LOG("Failed to create device: " << e.what());
			reportDeviceError(e, {});
		}

		if(!m_device)
			m_device.reset(new DummyDevice({}));

		m_device->setDspClockPercent(m_dspClockPercent);
		// Plugin::setDevice() carries it over to every device that replaces this one
		m_device->setResetOnTransport(m_resetOnTransport);

		m_plugin.reset(new synthLib::Plugin(m_device.get(), [this](synthLib::Device* _device)
		{
			return onDeviceInvalid(_device);
		}));

		m_plugin->setResamplerMode(m_resamplerMode);

		return *m_plugin;
	}

	void Processor::updateLatencySamples()
	{
		m_reportedLatency = getCurrentLatency();
		m_latencySamples = m_reportedLatency.load();
	}

	void Processor::getStateInformation(std::vector<uint8_t>& _destData)
	{
#if !SYNTHLIB_DEMO_MODE
		PluginStream ss;
		ss.write(g_saveMagic);
		ss.write(g_saveVersion);
		std::vector<uint8_t> buffer;
		saveCustomData(buffer);
		ss.write(buffer);
		std::vector<uint8_t> buf;
		ss.toVector(buf);
		_destData.insert(_destData.end(), buf.begin(), buf.end());
#endif
	}

	void Processor::getCurrentProgramStateInformation(StateBlock& _destData)
	{
#if !SYNTHLIB_DEMO_MODE
		std::vector<uint8_t> state;
		getPlugin().getState(state, synthLib::StateTypeCurrentProgram);
		_destData.insert(_destData.end(), state.begin(), state.end());
#endif
	}

	std::string Processor::getName() const
	{
		return getProperties().name;
	}

	void Processor::processAudio(const AudioBlock& _block, std::vector<synthLib::SMidiEvent>& _midi)
	{
		ScopedFlushToZero ftz;

		const auto numSamples = _block.numSamples;
		m_nonRealtimeBlock.store(_block.nonRealtime, std::memory_order_relaxed);
		m_hostAudioWorkgroup.onBlock(numSamples, m_sampleRate, _block.nonRealtime);
		const auto numIns = static_cast<int>(_block.inputs.size());
		const auto numOuts = static_cast<int>(_block.outputs.size());

		// An output the host renders in place of an input is that input: an effect's outputs are not cleared first, as the
		// inputs would go with them. Every other output starts silent.
		const auto aliasesInput = [&](const float* _out)
		{
			for(int ch = 0; ch < numIns; ++ch)
			{
				if(_block.inputs[static_cast<size_t>(ch)] == _out)
					return true;
			}
			return false;
		};
		for(int ch = 0; ch < numOuts; ++ch)
		{
			if(!aliasesInput(_block.outputs[static_cast<size_t>(ch)]))
				std::fill_n(_block.outputs[static_cast<size_t>(ch)], numSamples, 0.0f);
		}

		synthLib::TAudioInputs inputs{};
		synthLib::TAudioOutputs outputs{};

		// a test input replaces what the host sends
		if(std::atomic_load(&m_testInput))
		{
			auto& scratch = m_testInputScratch;
			// sized here, not in prepareToPlay (upstream, shared with the original plug-in lane); this test-only path may
			// allocate when the block size or channel count grows
			if(scratch.size() != static_cast<size_t>(numIns))
				scratch.resize(static_cast<size_t>(numIns));
			for(auto& ch : scratch)
				if(ch.size() < numSamples)
					ch.resize(numSamples);
			for(int ch = 0; ch < numIns && ch < static_cast<int>(scratch.size()); ++ch)
				std::copy_n(_block.inputs[static_cast<size_t>(ch)], std::min<size_t>(numSamples, scratch[static_cast<size_t>(ch)].size()), scratch[static_cast<size_t>(ch)].begin());
			injectTestInput(_block, scratch);
			for(int ch = 0; ch < numIns && ch < static_cast<int>(scratch.size()) && ch < static_cast<int>(inputs.size()); ++ch)
				inputs[static_cast<size_t>(ch)] = scratch[static_cast<size_t>(ch)].data();
		}
		else
		{
			for(int ch = 0; ch < numIns && ch < static_cast<int>(inputs.size()); ++ch)
				inputs[static_cast<size_t>(ch)] = _block.inputs[static_cast<size_t>(ch)];
		}

		// An effect takes a mono input too (isBusesLayoutSupported of the original): played on both of the device's inputs. A
		// copy, so that neither input is the output of an in-place host, which the device writes while it still reads.
		if(!getProperties().isSynth && numIns == 1 && m_busesProperties.inputs.size() == 1 && inputs.size() >= 2)
		{
			if(m_monoInput.size() < numSamples)
				m_monoInput.resize(numSamples);	// prepared for the host's maximum block; larger only when the host broke its contract
			std::copy_n(inputs[0], numSamples, m_monoInput.begin());
			inputs[0] = inputs[1] = m_monoInput.data();
		}

		for(int ch = 0; ch < numOuts && ch < static_cast<int>(outputs.size()); ++ch)
			outputs[static_cast<size_t>(ch)] = _block.outputs[static_cast<size_t>(ch)];

		m_programChangeRouter.releaseStaleHold([this](const synthLib::SMidiEvent& _ev) { getPlugin().addMidiEvent(_ev); });

		for(auto& ev : _midi)
		{
			ev.source = synthLib::MidiEventSource::Host;
			if(!ev.sysex.empty())
				synthLib::MidiToSysex::removeDuplicateFraming(ev.sysex);
			addMidiEvent(ev);
		}
		_midi.clear();

		const bool isPlaying = _block.isPlaying;
		float bpm = 0.0f;
		double ppqPos = 0.0;
		if(_block.hasBpm)
		{
			bpm = static_cast<float>(_block.bpm);
			processBpm(bpm);
		}
		if(_block.hasPpq)
			ppqPos = _block.ppqPosition;

		getPlugin().process(inputs, outputs, numSamples, bpm, ppqPos, isPlaying, _block.hasPpq, _block.loop, _block.nonRealtime);

		if(getCurrentLatency() != m_reportedLatency || getPlugin().hasPendingDeviceSamplerate())
		{
			if(!m_asyncUpdatePending.exchange(true))
				m_mainThread.post([this] { m_asyncUpdatePending = false; handleAsyncUpdate(); });
		}

		applyOutputGain(outputs, numSamples);

		captureAudioBlock(_block);
		m_outputLevels.process(_block.outputs.data(), numOuts, static_cast<int>(numSamples), m_hostSamplerate);

		m_midiOut.clear();
		getPlugin().getMidiOut(m_midiOut);

		for(auto& e : m_midiOut)
		{
			addMidiEvent(e);

			if(!getMidiRoutingMatrix().enabled(e, synthLib::MidiEventSource::Host))
				continue;

			auto out = e;
			out.offset = 0;
			_midi.push_back(out);
		}

		{
			const std::scoped_lock lock(m_hostFeedbackMutex);
			for(const auto& e : m_hostFeedbackQueue)
			{
				auto out = e;
				out.offset = 0;
				_midi.push_back(out);
			}
			m_hostFeedbackQueue.clear();
		}
	}

	void Processor::processAudioBypassed(const AudioBlock& _block, std::vector<synthLib::SMidiEvent>&)
	{
		const auto sampleCount = _block.numSamples;
		const auto outCount = static_cast<uint32_t>(_block.outputs.size());
		const auto inCount = static_cast<uint32_t>(_block.inputs.size());

		if(getProperties().isSynth || inCount == 0)
		{
			for(uint32_t ch = 0; ch < outCount; ++ch)
				std::fill_n(_block.outputs[ch], sampleCount, 0.0f);
			return;
		}

		// a mono input plays on both outputs; written into the delay lines before either output is read back, which an in-place
		// host would otherwise overwrite under the second one
		if(inCount == 1)
		{
			for(uint32_t outCh = 0; outCh < outCount; ++outCh)
				m_bypassBuffer.write(_block.inputs[0], outCh, sampleCount, m_latencySamples);
			for(uint32_t outCh = 0; outCh < outCount; ++outCh)
				m_bypassBuffer.read(_block.outputs[outCh], outCh, sampleCount);
			return;
		}

		uint32_t inCh = 0;
		for(uint32_t outCh = 0; outCh < outCount; ++outCh)
		{
			m_bypassBuffer.write(_block.inputs[inCh], outCh, sampleCount, m_latencySamples);
			m_bypassBuffer.read(_block.outputs[outCh], outCh, sampleCount);
			++inCh;
			if(inCh >= inCount)
				inCh = 0;
		}
	}

	void Processor::captureAudioBlock(const AudioBlock& _block)
	{
		if(m_captureState.load(std::memory_order_acquire) != CaptureState::Recording)
			return;

		const int capacity = m_captureBuffer.getNumSamples();
		const int limit = std::min(m_captureMaxFrames.load(std::memory_order_relaxed), capacity);
		const int pos = m_capturePos.load(std::memory_order_relaxed);
		const int room = limit - pos;

		if(room <= 0)
		{
			m_captureState.store(CaptureState::Done, std::memory_order_release);
			return;
		}

		const int n = std::min(static_cast<int>(_block.numSamples), room);
		const int srcChannels = static_cast<int>(_block.outputs.size());

		for(int ch = 0; ch < m_captureBuffer.getNumChannels(); ++ch)
		{
			float* dst = m_captureBuffer.getWritePointer(ch) + pos;
			if(srcChannels <= 0)
			{
				std::fill_n(dst, n, 0.0f);
				continue;
			}
			const int srcCh = ch < srcChannels ? ch : srcChannels - 1;
			std::copy_n(_block.outputs[static_cast<size_t>(srcCh)], n, dst);
		}

		m_capturePos.store(pos + n, std::memory_order_release);

		if(pos + n >= limit)
			m_captureState.store(CaptureState::Done, std::memory_order_release);
	}

	Processor::AudioCaptureResult Processor::stopAudioCapture(const std::string& _wavPath)
	{
		m_captureState.store(CaptureState::Done, std::memory_order_release);

		AudioCaptureResult r;
		const int channels = m_captureBuffer.getNumChannels();
		const int frames = std::max(0, std::min(m_capturePos.load(std::memory_order_acquire), m_captureBuffer.getNumSamples()));

		r.valid = true;
		r.started = m_captureStarted.load(std::memory_order_relaxed);
		r.frames = static_cast<uint32_t>(frames);
		r.channels = static_cast<uint32_t>(channels);
		r.sampleRate = getSampleRate();

		double sumSquares = 0.0;
		float peak = 0.0f;
		for(int ch = 0; ch < channels; ++ch)
		{
			const float* data = m_captureBuffer.getReadPointer(ch);
			for(int i = 0; i < frames; ++i)
			{
				const float a = std::fabs(data[i]);
				if(a > peak)
					peak = a;
				sumSquares += static_cast<double>(data[i]) * data[i];
			}
		}
		const double sampleTotal = static_cast<double>(frames) * channels;
		r.peak = peak;
		r.rms = sampleTotal > 0.0 ? static_cast<float>(std::sqrt(sumSquares / sampleTotal)) : 0.0f;

		if(frames > 0 && !_wavPath.empty())
			writeWav16(_wavPath, m_captureBuffer, frames, channels, r.sampleRate);

		m_captureState.store(CaptureState::Idle, std::memory_order_release);
		return r;
	}

	Processor::TestInputResult Processor::startTestInput(const std::string& _path, const bool _loop)
	{
		// WAV only in the Pulp lane (the original plug-in lane also reads AIFF through the original framework's readers)
		TestInputResult r;
		std::vector<uint8_t> file;
		if(!baseLib::filesystem::readFile(file, _path))
		{
			r.error = "cannot read " + _path;
			return r;
		}
		synthLib::Data data;
		if(!synthLib::WavReader::load(data, nullptr, file.data(), file.size()))
		{
			r.error = "not a WAV file the reader understands: " + _path;
			return r;
		}

		auto input = std::make_shared<TestInput>();
		input->sampleRate = data.samplerate;
		input->loop = _loop;
		if(!toFloatChannels(input->audio, data))
		{
			r.error = "unsupported WAV sample format (16/24/32-bit integer or 32-bit float): " + _path;
			return r;
		}

		r.valid = true;
		r.channels = static_cast<uint32_t>(input->audio.size());
		r.frames = input->audio.empty() ? 0 : static_cast<uint32_t>(input->audio.front().size());
		r.fileSampleRate = input->sampleRate;

		m_testInputPrev = std::atomic_exchange(&m_testInput, input);
		return r;
	}

	void Processor::injectTestInput(const AudioBlock& _block, std::vector<std::vector<float>>& _inputs) const
	{
		const auto input = std::atomic_load(&m_testInput);
		if(!input || input->audio.empty())
			return;

		const auto frames = input->audio.front().size();
		const double hostRate = getSampleRate() > 0.0 ? getSampleRate() : input->sampleRate;
		const double step = input->sampleRate / hostRate;	// file frames per host frame
		double pos = input->pos.load(std::memory_order_relaxed);

		for(uint32_t i = 0; i < _block.numSamples; ++i)
		{
			if(pos >= static_cast<double>(frames))
			{
				if(!input->loop)
				{
					for(auto& ch : _inputs)
						std::fill(ch.begin() + i, ch.begin() + std::min<size_t>(_block.numSamples, ch.size()), 0.0f);
					break;
				}
				pos = std::fmod(pos, static_cast<double>(frames));
			}
			const auto i0 = static_cast<size_t>(pos);
			const auto i1 = std::min(i0 + 1, frames - 1);
			const auto frac = static_cast<float>(pos - static_cast<double>(i0));
			for(size_t ch = 0; ch < _inputs.size(); ++ch)
			{
				// a mono file feeds every input
				const auto& src = input->audio[std::min(ch, input->audio.size() - 1)];
				if(i < _inputs[ch].size())
					_inputs[ch][i] = src[i0] + (src[i1] - src[i0]) * frac;	// linear, see the design note
			}
			pos += step;
		}
		input->pos.store(pos, std::memory_order_relaxed);
	}

	void Processor::setCurrentProgram(int)
	{
	}

	const ProgramName Processor::getProgramName(int)
	{
		return m_programName;
	}

	void Processor::changeProgramName(int, const ProgramName& _newName)
	{
		m_programName = _newName;
	}
}
