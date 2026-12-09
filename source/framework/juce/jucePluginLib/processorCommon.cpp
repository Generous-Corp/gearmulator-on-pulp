// pluginLib::Processor: the members that do not need JUCE. processor.cpp holds the JUCE audio
// processor's side.

#include "processor.h"
#include "processorDetail.h"

#include <chrono>
#include <limits>
#include <thread>

#include "dummydevice.h"
#include "midiLearnManager.h"
#include "pluginVersion.h"
#include "tools.h"
#include "types.h"

#include "baseLib/binarystream.h"
#include "baseLib/filesystem.h"

#include "bridgeLib/commands.h"

#include "client/remoteDevice.h"

#include "synthLib/deviceException.h"
#include "synthLib/os.h"
#include "synthLib/midiBufferParser.h"
#include "synthLib/midiToSysex.h"
#include "synthLib/romLoader.h"
#include "synthLib/wavWriter.h"

#include "dsp56kBase/fastmath.h"
#include "dsp56kBase/logging.h"

#include "juceUiLib/messageBox.h"

namespace synthLib
{
	class DeviceException;
}

namespace pluginLib
{
	using namespace processorDetail;

	// Whether the last start found a ROM this plugin boots, for the Plugin Manager to show beside the
	// product (BUG-10495): only the plugin can tell a ROM from any other file. The file's date says when,
	// so the Plugin Manager does not judge a ROM put in place since by it. Written with CR LF line ends, as
	// the original plug-in writes it.
	void writeRomStatus(const std::string& _configFolder, const bool _valid)
	{
		baseLib::filesystem::createDirectory(_configFolder);	// false when it exists already
		const std::string text = _valid ? "{\"valid\":true}\r\n" : "{\"valid\":false}\r\n";
		baseLib::filesystem::atomicReplace(baseLib::filesystem::validatePath(_configFolder) + "romStatus.json",
			reinterpret_cast<const uint8_t*>(text.data()), text.size());
	}

	void Processor::addMidiEvent(const synthLib::SMidiEvent& _ev)
	{
		// Both counter and flag are sequentially consistent: either shutdown() sees this call, or this call sees the flag
		m_midiInputCalls.fetch_add(1);
		struct Leave
		{
			std::atomic<uint32_t>& calls;
			~Leave() { calls.fetch_sub(1); }
		} leave{m_midiInputCalls};

		if (m_shutdown)
			return;

		audioCaptureCheckArm(_ev);

		// before midi learn or the program change router get a chance to swallow the event: a skin
		// drawing a keyboard wants to see what was played either way
		m_midiNotifier.onMidiEvent(_ev);

		auto toDevice = m_midiRoutingMatrix.enabled(_ev, synthLib::MidiEventSource::Device);

		// Process through MIDI Learn translator first
		if (_ev.source != synthLib::MidiEventSource::Device)
		{
			if (m_midiLearnTranslator && m_midiLearnTranslator->processMidiInput(_ev))
			{
				// MIDI event was consumed by MIDI Learn (learned mapping or learning mode)
				return;
			}

			if (toDevice)
			{
				std::vector<synthLib::SMidiEvent> replacement;

				switch (m_programChangeRouter.processMidiEvent(_ev, replacement))
				{
				case ProgramChangeRouter::Result::Forward:
					break;
				case ProgramChangeRouter::Result::Held:
					toDevice = false;
					break;
				case ProgramChangeRouter::Result::Consumed:
					// a program change that loads a patch from the patch manager
					for (const auto& ev : replacement)
						getPlugin().addMidiEvent(ev);
					return;
				}
			}
		}

		if (m_midiRoutingMatrix.enabled(_ev, synthLib::MidiEventSource::Editor))
			getController().enqueueMidiMessages({_ev});
		if (toDevice)
			getPlugin().addMidiEvent(_ev);
		if (m_midiRoutingMatrix.enabled(_ev, synthLib::MidiEventSource::Physical))
			m_midiPorts.send(_ev);
	}

	Controller& Processor::getController()
	{
	    if (m_controller == nullptr)
		{
	        m_controller.reset(createController());
			
			// Initialize MIDI Learn translator with controller
			if (m_controller && !m_midiLearnTranslator && m_features.midiLearn)
			{
				m_midiLearnTranslator = std::make_unique<MidiLearnTranslator>(*m_controller, m_controller->getParameterDescriptions().getControllerMap());
				
				// Setup MIDI feedback callback
				m_midiLearnTranslator->setOnSendMidiOutput([this](const synthLib::MidiEventSource _target, const synthLib::SMidiEvent& _event)
				{
					if (_target == synthLib::MidiEventSource::Editor && _event.source != synthLib::MidiEventSource::Editor)
						getController().enqueueMidiMessages({_event});
					else if (_target == synthLib::MidiEventSource::Physical && _event.source != synthLib::MidiEventSource::Physical)
						m_midiPorts.send(_event);
					else if (_target == synthLib::MidiEventSource::Host && _event.source != synthLib::MidiEventSource::Host)
						addHostMidiFeedback(_event);
				});

				// Load default MIDI learn preset from disk. DAW state restore
				// (setStateInformation) will override this if present.
				loadDefaultMidiLearnPreset();
			}

			// the controller reads the state of the device once, here instead of in each product's constructor
			if (m_controller)
				m_controller->onStateLoaded();
		}

	    return *m_controller;
	}

	bridgeClient::RemoteDevice* Processor::createRemoteDevice(const synthLib::DeviceCreateParams& _params)
	{
		bridgeLib::PluginDesc desc;
		getPluginDesc(desc);
		return new bridgeClient::RemoteDevice(_params, std::move(desc), m_remoteHost, m_remotePort);
	}

	void Processor::getRemoteDeviceParams(synthLib::DeviceCreateParams& _params) const
	{
		_params.preferredSamplerate = getPreferredDeviceSamplerate();
		_params.hostSamplerate = getHostSamplerate();

		if (m_voiceExpansion)
			_params.customData |= 1;
	}

	bridgeClient::RemoteDevice* Processor::createRemoteDevice()
	{
		synthLib::DeviceCreateParams params;
		getRemoteDeviceParams(params);
		return createRemoteDevice(params);
	}

	synthLib::Device* Processor::createDevice()
	{
		synthLib::Device* device = nullptr;

		try
		{
			// a product that has a better text for a missing ROM throws it from getRemoteDeviceParams
			synthLib::DeviceCreateParams params;
			getRemoteDeviceParams(params);
			params.homePath = getDataFolder();

			device = newDevice(params);
		}
		catch (const synthLib::DeviceException& e)
		{
			if (e.errorCode() == synthLib::DeviceError::FirmwareMissing)
				writeRomStatus(getConfigFolder(), false);
			throw;
		}

		writeRomStatus(getConfigFolder(), device->isValid());

		if(!device->isValid())
		{
			delete device;
			throw synthLib::DeviceException(synthLib::DeviceError::FirmwareMissing, getProperties().name + ": no valid firmware ROM found");
		}
		return device;
	}

	bool Processor::setLatencyBlocks(uint32_t _blocks)
	{
		if (!getPlugin().setLatencyBlocks(_blocks))
			return false;
		updateLatencySamples();
		return true;
	}

	uint32_t Processor::getCurrentLatency()
	{
		return getProperties().isSynth ? getPlugin().getLatencyMidiToOutput() : getPlugin().getLatencyInputToOutput();
	}

	void Processor::handleAsyncUpdate()
	{
		// Order matters: switching the resampler moves the latency, so publish it afterwards.
		getPlugin().applyPendingDeviceSamplerate();
		updateLatencySamples();
	}

	void Processor::saveCustomData(std::vector<uint8_t>& _targetBuffer)
	{
		baseLib::BinaryStream s;
		saveChunkData(s);
		s.toVector(_targetBuffer, true);
	}

	bool Processor::loadCustomData(const std::vector<uint8_t>& _sourceBuffer)
	{
		if(_sourceBuffer.empty())
			return true;

		// In Vavra, the only data we had was the gain parameters
		if(_sourceBuffer.size() == sizeof(float) * 2 + sizeof(uint32_t))
		{
			baseLib::BinaryStream ss(_sourceBuffer);
			readGain(ss);
			return true;
		}

		baseLib::BinaryStream s(_sourceBuffer);
		baseLib::ChunkReader cr(s);

		loadChunkData(cr);

		// the chunk is only written while the voice expansion is on, a state without it had it off
		const auto voiceExpansion = m_voiceExpansion;
		m_voiceExpansion = false;

		const auto result = _sourceBuffer.empty() || (cr.tryRead() && cr.numRead() > 0);

		if (!result)
			m_voiceExpansion = voiceExpansion;

		// Compare with the device, not with the setting before the load: REMO creates a remote device while reading,
		// with the setting read so far, also when a later chunk fails. Without a device yet, the one created later gets
		// the setting anyway
		if (m_plugin && m_voiceExpansion != m_deviceVoiceExpansion)
			rebootDevice();

		return result;
	}

	bool Processor::getStateForSaving(std::vector<uint8_t>& _state)
	{
		return getPlugin().getState(_state, synthLib::StateTypeGlobal);
	}

	void Processor::saveChunkData(baseLib::BinaryStream& s)
	{
		// before REMO: reading REMO creates the remote device, which has to get the voice expansion right away
		if (m_voiceExpansion)
		{
			baseLib::ChunkWriter cw(s, "VEXP", 1);
			s.write<uint8_t>(1);
		}

		// after VEXP, which only sets the flag, and before REMO: reading it creates the device of that firmware, which
		// gets the voice expansion right away and is the one REMO and the device state go to
		if (m_firmwareIndex < m_firmwareNames.size())
		{
			baseLib::ChunkWriter cw(s, m_firmwareChunk.id, m_firmwareChunk.version);
			m_firmwareChunk.write(s, m_firmwareIndex);
		}

		// it is important that this is stored before other chunks to restore state to the remote properly
		if (m_deviceType == DeviceType::Remote)
		{
			baseLib::ChunkWriter cw(s, "REMO", 1);
			s.write(static_cast<int32_t>(m_deviceType));
			s.write(m_remoteHost);
			s.write(m_remotePort);
		}

		{
			std::vector<uint8_t> buffer;
			getStateForSaving(buffer);

			baseLib::ChunkWriter cw(s, "MIDI", 1);
			s.write(buffer);
		}
		{
			baseLib::ChunkWriter cw(s, "GAIN", 1);
			s.write<uint32_t>(1);	// version
			s.write(m_inputGain.load());
			s.write(m_outputGain.load());
		}

		if(m_dspClockPercent != 100)
		{
			baseLib::ChunkWriter cw(s, "DSPC", 1);
			s.write(m_dspClockPercent);
		}

		if(m_preferredDeviceSamplerate > 0)
		{
			baseLib::ChunkWriter cw(s, "DSSR", 1);
			s.write(m_preferredDeviceSamplerate);
		}

		{
			baseLib::ChunkWriter cw(s, "TRST", 1);
			s.write<uint8_t>(m_resetOnTransport ? 1 : 0);
		}

		{
			// Always written, including Legacy. The default is Mame HQ now, so a state that omits the
			// chunk cannot be read as "Legacy was chosen" any more - it means the state predates this
			// and the setting falls back to the one the user last picked. (BUG-10273, BUG-10277)
			baseLib::ChunkWriter cw(s, "RSMP", 1);
			s.write(static_cast<uint8_t>(m_resamplerMode));
		}

		if (m_features.physicalMidiPorts)
			m_midiPorts.saveChunkData(s);
		m_skinVariables.saveChunkData(s);
		if (m_features.midiRoutingMatrix)
			m_midiRoutingMatrix.saveChunkData(s);

		if (m_midiLearnTranslator)
			m_midiLearnTranslator->saveChunkData(s);

		if (m_programName != g_defaultProgramName)
		{
			baseLib::ChunkWriter cw(s, "PROG", 1);
			s.write(m_programName);
		}
	}

	void Processor::loadChunkData(baseLib::ChunkReader& _cr)
	{
		_cr.add("MIDI", 1, [this](baseLib::BinaryStream& _binaryStream, uint32_t _version)
		{
			std::vector<uint8_t> buffer;
			_binaryStream.read(buffer);
			getPlugin().setState(buffer);
		});

		_cr.add("GAIN", 1, [this](baseLib::BinaryStream& _binaryStream, uint32_t _version)
		{
			readGain(_binaryStream);
		});

		_cr.add("DSPC", 1, [this](baseLib::BinaryStream& _binaryStream, uint32_t _version)
		{
			auto p = _binaryStream.read<uint32_t>();
			p = dsp56k::clamp<uint32_t>(p, 50, 200);
			setDspClockPercent(p);
		});

		_cr.add("DSSR", 1, [this](baseLib::BinaryStream& _binaryStream, uint32_t _version)
		{
			const auto sr = _binaryStream.read<float>();
			setPreferredDeviceSamplerate(sr);
		});

		_cr.add("RSMP", 1, [this](baseLib::BinaryStream& _binaryStream, uint32_t _version)
		{
			const auto mode = _binaryStream.read<uint8_t>();
			if(mode < static_cast<uint8_t>(synthLib::Resampler::Mode::Count))
				setResamplerMode(static_cast<synthLib::Resampler::Mode>(mode));
		});

		// a state from before has none and keeps the default, on
		_cr.add("TRST", 1, [this](baseLib::BinaryStream& _binaryStream, uint32_t _version)
		{
			setResetOnTransport(_binaryStream.read<uint8_t>() != 0);
		});

		_cr.add("PROG", 1, [this](baseLib::BinaryStream& _binaryStream, uint32_t _version)
		{
			m_programName = _binaryStream.readString();
		});

		_cr.add("VEXP", 1, [this](baseLib::BinaryStream& _binaryStream, uint32_t _version)
		{
			m_voiceExpansion = _binaryStream.read<uint8_t>() != 0;
		});

		// a state that names an image that is not there keeps the running one
		if (m_firmwareChunk.find)
		{
			_cr.add(m_firmwareChunk.id, m_firmwareChunk.version, [this](baseLib::BinaryStream& _binaryStream, const uint32_t _version)
			{
				if (const auto index = m_firmwareChunk.find(_binaryStream, _version))
					selectFirmware(*index);
			});
		}

		_cr.add("REMO", 1, [this](baseLib::BinaryStream& _binaryStream, uint32_t _version)
		{
			const auto type = static_cast<DeviceType>(_binaryStream.read<int32_t>());
			const auto host = _binaryStream.readString();
			const auto port = _binaryStream.read<uint32_t>();
			if (type == DeviceType::Remote && m_features.dspBridge)
				setRemoteDevice(host, port);
		});

		if (m_features.physicalMidiPorts)
			m_midiPorts.loadChunkData(_cr);
		m_skinVariables.loadChunkData(_cr);
		if (m_features.midiRoutingMatrix)
			m_midiRoutingMatrix.loadChunkData(_cr);
		
		if (m_midiLearnTranslator)
			m_midiLearnTranslator->loadChunkData(_cr);
	}

	void Processor::readGain(baseLib::BinaryStream& _s)
	{
		const auto version = _s.read<uint32_t>();
		if (version != 1)
			return;
		m_inputGain = _s.read<float>();
		m_outputGain = _s.read<float>();
	}

	bool Processor::setDspClockPercent(const uint32_t _percent)
	{
		if(!m_device)
			return false;
		// under the processing lock: a remote device's request must not overlap the audio thread's, and a local
		// one must not change its clock in the middle of a block
		if(!getPlugin().setDspClockPercent(_percent))
			return false;
		m_dspClockPercent = _percent;
		return true;
	}

	uint32_t Processor::getDspClockPercent() const
	{
		if(!m_device)
			return m_dspClockPercent;
		return m_device->getDspClockPercent();
	}

	uint64_t Processor::getDspClockHz() const
	{
		if(!m_device)
			return 0;
		return m_device->getDspClockHz();
	}

	void Processor::setFeatures(const Features& _features)
	{
		m_features = _features;
		if (!m_features.midiLearn)
			m_midiLearnTranslator.reset();
		if (!m_features.physicalMidiPorts)
			m_midiPorts.close();
	}

	bool Processor::canModifyDspClock() const
	{
		if(!m_device)
			return false;
		return m_device->canModifyDspClock();
	}

	bool Processor::usesResampler() const
	{
		return !m_device || !m_device->followsHostSamplerate();
	}

	bool Processor::setPreferredDeviceSamplerate(const float _samplerate)
	{
		m_preferredDeviceSamplerate = _samplerate;

		if(!m_device)
			return false;

		return getPlugin().setPreferredDeviceSamplerate(_samplerate);
	}

	float Processor::getPreferredDeviceSamplerate() const
	{
		return m_preferredDeviceSamplerate;
	}

	std::vector<float> Processor::getDeviceSupportedSamplerates() const
	{
		if(!m_device)
			return {};
		std::vector<float> result;
		m_device->getSupportedSamplerates(result);
		return result;
	}

	std::vector<float> Processor::getDevicePreferredSamplerates() const
	{
		if(!m_device)
			return {};
		std::vector<float> result;
		m_device->getPreferredSamplerates(result);
		return result;
	}

	void Processor::setResamplerMode(const synthLib::Resampler::Mode _mode)
	{
		m_resamplerMode = _mode;

		// Do not reach for getPlugin() here: this is set from the config before anything else has
		// touched the plugin, and booting a device from there would cost seconds at construction.
		// A plugin created later picks the mode up in getPlugin().
		if (m_plugin)
			m_plugin->setResamplerMode(_mode);
	}

	bool Processor::canResetOnTransport() const
	{
		return m_device && m_device->canResetOnTransport();
	}

	void Processor::setResetOnTransport(const bool _enabled)
	{
		m_resetOnTransport = _enabled;

		// like the resampler mode, a device created later gets it in getPlugin()
		if (m_device)
			m_device->setResetOnTransport(_enabled);
	}

	std::optional<std::pair<const char*, uint32_t>> Processor::findResource(const BinaryDataRef& _binaryData,	const std::string& _filename)
	{
		for(uint32_t i=0; i<_binaryData.listSize; ++i)
		{
			if (_binaryData.originalFileNames[i] != _filename)
				continue;

			int size = 0;
			const auto res = _binaryData.getNamedResourceFunc(_binaryData.namedResourceList[i], size);
			return {std::make_pair(res, static_cast<uint32_t>(size))};
		}
		return {};
	}

	std::optional<std::pair<const char*, uint32_t>> Processor::findResource(const std::string& _filename) const
	{
		return findResource(m_properties.binaryData, _filename);
	}

	std::string Processor::getDataFolder(const bool _useFxFolder) const
	{
		return Tools::getPublicDataFolder(getProperties().vendor, getProductName(_useFxFolder));
	}

	void Processor::reportDeviceError(const synthLib::DeviceException& _e, const std::string& _debugText)
	{
		// Juce loads the LV2/VST3 versions of the plugin as part of the build process, if we open a message box in this case, the build process gets stuck
		if(genericUI::MessageBox::isHeadlessHost())
			return;

		std::string msg = _e.what();

		m_deviceError = _e.errorCode();

		if(_e.errorCode() == synthLib::DeviceError::FirmwareMissing)
		{
			msg += "\n\n";
			msg += "The firmware file needs to be copied to\n";
			msg += baseLib::filesystem::validatePath(getPublicRomFolder()) + "\n";
			msg += "\n";
			msg += "The target folder will be opened once you click OK. Copy the firmware to this folder, then click \"Reboot Device\" in the MIDI settings or reload the plugin.";
			msg += _debugText;
		}
		m_mainThread.postDelayed(2000, [alive = std::weak_ptr(m_alive), romFolder = getPublicRomFolder(), msg]
		{
			if (alive.expired())
				return;
			genericUI::MessageBox::showOk(genericUI::MessageBox::Icon::Warning,
				"Device Initialization failed", msg,
				[romFolder]
				{
					const auto& path = romFolder;
					baseLib::filesystem::createDirectory(path);
					genericUI::MessageBox::revealInFileManager(path);
				}
			);
		});
	}

	std::string Processor::getUserDataFolder(const bool _useFxFolder) const
	{
		return getDataFolder(_useFxFolder);
	}

	std::string Processor::getPublicRomFolder() const
	{
		return baseLib::filesystem::validatePath(getDataFolder() + "roms/");
	}

	std::string Processor::getConfigFolder(const bool _useFxFolder) const
	{
		return baseLib::filesystem::validatePath(getUserDataFolder(_useFxFolder) + "config/");
	}

	std::string Processor::getPatchManagerDataFolder(bool _useFxFolder) const
	{
		return baseLib::filesystem::validatePath(getUserDataFolder(_useFxFolder) + "patchmanager/");
	}

	std::string Processor::getConfigFile(const bool _useFxFolder) const
	{
		return getConfigFolder(_useFxFolder) + getProductName(_useFxFolder) + ".xml";
	}

	std::string Processor::getProductName(const bool _useFxName) const
	{
		const auto& p = getProperties();
		auto name = p.name;
		if(!_useFxName && !p.isSynth && name.substr(name.size()-2, 2) == "FX")
			return name.substr(0, name.size() - 2);
		return name;
	}

	void Processor::saveDefaultMidiLearnPreset()
	{
		if (!m_midiLearnTranslator)
			return;

		MidiLearnManager manager{getMidiLearnFolder()};
		manager.savePreset("__default", m_midiLearnTranslator->getPreset());
	}

	void Processor::loadDefaultMidiLearnPreset()
	{
		if (!m_midiLearnTranslator)
			return;

		MidiLearnManager manager{getMidiLearnFolder()};
		MidiLearnPreset preset;

		if (manager.loadPreset("__default", preset))
			m_midiLearnTranslator->setPreset(preset);
	}

	std::string Processor::getMidiLearnFolder() const
	{
		return getConfigFolder() + "midilearn";
	}

	void Processor::getPluginDesc(bridgeLib::PluginDesc& _desc) const
	{
		_desc.plugin4CC = getProperties().plugin4CC;
		_desc.pluginName = getProperties().name;
		_desc.pluginVersion = Version::getVersionNumber();
		_desc.sessionId = m_remoteSessionId;
	}

	void Processor::setDeviceType(const DeviceType _type, const bool _forceChange/* = false*/)
	{
		if(m_deviceType == _type && !_forceChange)
			return;

		try
		{
			if(auto* dev = createDevice(_type))
			{
				getPlugin().setDevice(dev);
				(void)m_device.release();
				m_device.reset(dev);
				m_deviceVoiceExpansion = m_voiceExpansion;
				m_deviceType = _type;
			}
		}
		catch(synthLib::DeviceException& e)
		{
			genericUI::MessageBox::showOk(genericUI::MessageBox::Icon::Warning,
				getProperties().name + " - Failed to switch device type",
				std::string("Failed to create device:\n\n") + 
				e.what() + "\n\n");
		}

		if(_type != DeviceType::Remote)
			m_remoteSessionId = generateRemoteSessionId();
	}

	void Processor::setRemoteDevice(const std::string& _host, const uint32_t _port)
	{
		if(m_remotePort == _port && m_remoteHost == _host && m_deviceType == DeviceType::Remote)
			return;

		m_remoteHost = _host;
		m_remotePort = _port;
		setDeviceType(DeviceType::Remote, true);
	}

	void Processor::destroyController()
	{
		m_midiLearnTranslator.reset();
		m_controller.reset();
	}

	//==============================================================================
	void Processor::prepareToPlay(double sampleRate, int samplesPerBlock)
	{
		// Use this method as the place to do any pre-playback
		// initialisation that you need
		m_hostSamplerate = static_cast<float>(sampleRate);

		getPlugin().setHostSamplerate(static_cast<float>(sampleRate), m_preferredDeviceSamplerate);
		getPlugin().setBlockSize(samplesPerBlock);

		updateLatencySamples();

		prepareOutputMap(samplesPerBlock);

		// (Re)allocate the audio-capture buffer for this sample rate, hard-capped so a capture that is never
		// stopped cannot grow unbounded. Done here (no audio running) so the audio thread never allocates.
		{
			constexpr double captureMaxSeconds = 30.0;
			m_captureState.store(CaptureState::Idle, std::memory_order_release);
			m_capturePos.store(0, std::memory_order_relaxed);
			m_captureMaxFrames.store(0, std::memory_order_relaxed);
			m_captureBuffer.setSize(g_captureChannels, static_cast<int>(captureMaxSeconds * sampleRate), false, true, true);
			m_captureBuffer.clear();
		}
	}

	void Processor::releaseResources()
	{
		// When playback stops, you can use this as an opportunity to free up any
		// spare memory, etc.
	}

	void Processor::setStateInformation (const void* _data, const int _sizeInBytes)
	{
		// You should use this method to restore your parameters from this memory block,
	    // whose contents will have been created by the getStateInformation() call.
		setState(_data, _sizeInBytes);
	}

	void Processor::setCurrentProgramStateInformation(const void* data, int sizeInBytes)
	{
		setState(data, sizeInBytes);
	}
		
	bool Processor::acceptsMidi() const
	{
		return getProperties().wantsMidiInput;
	}

	bool Processor::producesMidi() const
	{
		return getProperties().producesMidiOut;
	}

	bool Processor::isMidiEffect() const
	{
		return getProperties().isMidiEffect;
	}

	void Processor::audioCaptureCheckArm(const synthLib::SMidiEvent& _ev)
	{
		// A played note-on (not a device echo) starts a pending (armed) capture.
		if(m_captureState.load(std::memory_order_acquire) != CaptureState::Armed)
			return;
		if(_ev.source == synthLib::MidiEventSource::Device)
			return;
		if((_ev.a & 0xf0) != synthLib::M_NOTEON || _ev.c == 0)
			return;
		m_captureStarted.store(true, std::memory_order_relaxed);
		m_captureState.store(CaptureState::Recording, std::memory_order_release);
	}

	void Processor::startAudioCapture(const uint32_t _maxFrames, const bool _armOnNote)
	{
		// Halt any in-flight capture first; the audio thread stops touching the buffer once state != Recording.
		m_captureState.store(CaptureState::Idle, std::memory_order_release);
		const int capacity = m_captureBuffer.getNumSamples();
		const int frames = _maxFrames == 0 ? capacity : std::min(static_cast<int>(_maxFrames), capacity);
		m_captureMaxFrames.store(frames, std::memory_order_relaxed);
		m_captureStarted.store(!_armOnNote, std::memory_order_relaxed);
		m_capturePos.store(0, std::memory_order_release);
		m_captureState.store(_armOnNote ? CaptureState::Armed : CaptureState::Recording, std::memory_order_release);
	}

	bool Processor::isAudioCaptureActive() const
	{
		const auto s = m_captureState.load(std::memory_order_acquire);
		return s == CaptureState::Armed || s == CaptureState::Recording;
	}

	bool Processor::stopTestInput()
	{
		m_testInputPrev = std::atomic_exchange(&m_testInput, std::shared_ptr<TestInput>());
		return m_testInputPrev != nullptr;
	}

#if !SYNTHLIB_DEMO_MODE
	void Processor::setState(const void* _data, const size_t _sizeInBytes)
	{
		if(_sizeInBytes < 1)
			return;

		std::vector<uint8_t> state;
		state.resize(_sizeInBytes);
		memcpy(state.data(), _data, _sizeInBytes);

		PluginStream ss(state);

		if (ss.checkString(g_saveMagic))
		{
			try
			{
				const std::string magic = ss.readString();

				if (magic != g_saveMagic)
					return;

				const auto version = ss.read<uint32_t>();

				if (version > g_saveVersion)
					return;

				std::vector<uint8_t> buffer;

				if(version == 1)
				{
					ss.read(buffer);
					getPlugin().setState(buffer);
				}

				ss.read(buffer);

				if(!buffer.empty())
				{
					try
					{
						loadCustomData(buffer);
					}
					catch (std::range_error&)
					{
					}
				}
			}
			catch (std::range_error& e)
			{
				LOG("Failed to read state: " << e.what());
				return;
			}
		}
		else
		{
			getPlugin().setState(state);
		}

		if (hasController())
			getController().onStateLoaded();
	}
#endif

	//==============================================================================

	int Processor::getNumPrograms()
	{
		return 1; // NB: some hosts don't cope very well if you tell them there are 0 programs,
				  // so this should be at least 1, even if you're not really implementing programs.
	}

	int Processor::getCurrentProgram()
	{
		return 0;
	}

	void Processor::addHostMidiFeedback(const synthLib::SMidiEvent& _event)
	{
		const std::scoped_lock lock(m_hostFeedbackMutex);
		m_hostFeedbackQueue.push_back(_event);
	}

	double Processor::getTailLengthSeconds() const
	{
		return 0.0f;
	}

	void Processor::onDeviceInvalid(synthLib::Device* _device)
	{
		// The audio thread must neither wait for a reconnect nor boot a device, and setDevice() takes the locks that
		// process() holds. The device is replaced on the message thread, the plugin outputs silence until then
		m_mainThread.post([this, alive = std::weak_ptr(m_alive), _device]
		{
			if (!alive.expired())
				replaceInvalidDevice(_device);
		});
	}

	void Processor::setVoiceExpansion(const bool _enabled)
	{
		if (m_voiceExpansion == _enabled)
			return;
		m_voiceExpansion = _enabled;
		rebootDevice();
	}

	bool Processor::rescanFirmwareAndReboot()
	{
		auto names = findNewFirmwareImages();
		m_firmwareNames.insert(m_firmwareNames.end(), std::make_move_iterator(names.begin()), std::make_move_iterator(names.end()));

		const auto rebooted = rebootDevice();

		// a product without a list of images looks its firmware up on each reboot, it may be another one now
		if (!names.empty() || m_firmwareNames.empty())
			evFirmwareChanged.retain(m_firmwareIndex);

		return rebooted;
	}

	bool Processor::rebootDevice()
	{
		// Make sure the plugin (and with it the device it wraps) exists before we
		// build its replacement, otherwise the lazy creation below would boot a
		// device just to throw it away again.
		auto& plugin = getPlugin();

		try
		{
			// Recreate the device type that is actually in use. Creating a local
			// device unconditionally would silently drop a remote (bridged)
			// session while m_deviceType still claims Remote.
			synthLib::Device* device = createDevice(m_deviceType);
			if(!device)
				return false;

			// Carry over what lives on the processor rather than in the device
			// state blob. Latency and samplerate are reapplied by setDevice(),
			// which also transfers the state of the device being replaced.
			device->setDspClockPercent(m_dspClockPercent);

			plugin.setDevice(device);
			(void)m_device.release();
			m_device.reset(device);
			m_deviceVoiceExpansion = m_voiceExpansion;

			// The same resync a DAW restore performs: the editor is talking to a
			// device that just came up fresh, so it has to re-read it.
			if(hasController())
				getController().onStateLoaded();

			return true;
		}
		catch(const synthLib::DeviceException& e)
		{
			genericUI::MessageBox::showOk(genericUI::MessageBox::Icon::Warning,
				"Device creation failed:",
				std::string("Failed to create device:\n\n") + 
				e.what() + "\n\n");
			return false;
		}
	}

	void Processor::shutdown()
	{
		if (m_shutdown.exchange(true))
			return;

		// a JUCE MIDI input thread would otherwise keep calling in
		m_midiPorts.close();

		// whoever got past the flag before it was raised is still running, the teardown that follows must wait for it
		while (m_midiInputCalls.load() != 0)
			std::this_thread::yield();

		m_alive.reset();
	}

	synthLib::Device* Processor::createDevice(const DeviceType _type)
	{
		switch (_type)
		{
		case DeviceType::Local:		return createDevice();
		case DeviceType::Remote:	return createRemoteDevice();
		case DeviceType::Dummy:		return new DummyDevice({});
		}
		return nullptr;
	}

	void Processor::replaceInvalidDevice(const synthLib::Device* _device)
	{
		// replaced already, by a reboot or a device type switch that was queued before
		if (getPlugin().getDevice() != _device)
			return;

		if(dynamic_cast<const bridgeClient::RemoteDevice*>(_device))
		{
			try
			{
				// attempt one reconnect
				auto* newDevice = createRemoteDevice();
				if(newDevice && newDevice->isValid())
				{
					getPlugin().setDevice(newDevice);
					(void)m_device.release();
					m_device.reset(newDevice);
					m_deviceVoiceExpansion = m_voiceExpansion;
					if (hasController())
						getController().onStateLoaded();
					return;
				}
				delete newDevice;
			}
			catch (synthLib::DeviceException& e)
			{
				genericUI::MessageBox::showOk(genericUI::MessageBox::Icon::Warning,
					"Device creation failed:",
					std::string("The connection to the remote server has been lost and a reconnect failed. Processing mode has been switched to local processing\n\n") + 
					e.what() + "\n\n");
			}
		}

		setDeviceType(DeviceType::Local, true);

		if (hasController())
			getController().onStateLoaded();
	}

	void Processor::setFirmwareImages(std::vector<std::string> _names, FirmwareChunk _chunk)
	{
		m_firmwareNames = std::move(_names);
		m_firmwareChunk = std::move(_chunk);
		m_firmwareIndex = 0;
		evFirmwareChanged.retain(m_firmwareIndex);
	}

	bool Processor::selectFirmware(const uint32_t _index)
	{
		if (_index >= m_firmwareNames.size())
			return false;
		if (_index == m_firmwareIndex)
			return true;

		const auto previous = m_firmwareIndex;
		m_firmwareIndex = _index;

		// without a device yet, the one created later runs this image
		if (m_plugin && !rebootDevice())
		{
			m_firmwareIndex = previous;
			return false;
		}

		evFirmwareChanged.retain(m_firmwareIndex);
		return true;
	}
}
