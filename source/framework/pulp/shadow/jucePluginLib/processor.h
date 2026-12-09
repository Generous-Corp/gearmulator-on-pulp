#pragma once

// Pulp-lane shadow of jucePluginLib/processor.h: pluginLib::Processor without the framework audio
// processor base. Every member keeps its name; the framework-typed ones take plain types (audio as
// channel pointers, state as byte vectors, names as std::string). processorCommon.cpp compiles
// against this unchanged; pulpPluginLib/processorPulp.cpp implements the rest, and the product's
// pulp::format::Processor adapter calls processAudio and the state members. See
// doc/pulp/p3/N6-N7-design.md, "N6a-2 stand-ins".

#include <algorithm>
#include <atomic>
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <memory>
#include <mutex>

#include "audioLevels.h"
#include "bypassBuffer.h"
#include "controller.h"
#include "parameterHost.h"
#include "hostAudioWorkgroup.h"
#include "midiLearnTranslator.h"
#include "midiports.h"
#include "programChangeRouter.h"
#include "midiNotifier.h"
#include "skinVariables.h"

#include "baseLib/event.h"

#include "bridgeLib/types.h"

#include "synthLib/midiRoutingMatrix.h"
#include "synthLib/plugin.h"

namespace bridgeClient
{
	class RemoteDevice;
}

namespace bridgeLib
{
	struct PluginDesc;
}

namespace baseLib
{
	class BinaryStream;
	class ChunkReader;
}

namespace synthLib
{
	struct DeviceCreateParams;
	class DeviceException;
	class Plugin;
	struct SMidiEvent;
}

namespace pluginLib
{
	// the channel layout of a stereo bus, typed for this framework's BusesProperties
	constexpr uint32_t stereoBus() { return 2; }

	// the types of a program's name and of a state block in this frontend's processor interface
	using ProgramName = std::string;
	using StateBlock = std::vector<uint8_t>;

	// the AudioBuffer members processorCommon.cpp uses on the capture buffer
	class CaptureBuffer
	{
	public:
		void setSize(int _channels, int _samples, bool _keep = false, bool _clear = false, bool _avoidRealloc = false);
		void clear();
		int getNumSamples() const { return m_samples; }
		int getNumChannels() const { return static_cast<int>(m_data.size()); }
		const float* getReadPointer(int _channel) const { return m_data[static_cast<size_t>(_channel)].data(); }
		float* getWritePointer(int _channel) { return m_data[static_cast<size_t>(_channel)].data(); }
	private:
		std::vector<std::vector<float>> m_data;
		int m_samples = 0;
	};

	class Processor
	{
		friend struct ProcessorThreadingTest;	// threadingTest.cpp: teardown waits for MIDI input under way
	public:
		// the buses a product declares
		struct BusesProperties
		{
			struct Bus { std::string name; uint32_t channels; bool enabled; };
			std::vector<Bus> inputs;
			std::vector<Bus> outputs;
			BusesProperties withInput(std::string _name, const uint32_t _channels, const bool _enabled) const { auto r = *this; r.inputs.push_back({std::move(_name), _channels, _enabled}); return r; }
			BusesProperties withOutput(std::string _name, const uint32_t _channels, const bool _enabled) const { auto r = *this; r.outputs.push_back({std::move(_name), _channels, _enabled}); return r; }
		};

		// one block of audio for processAudio: the host's buffers as channel pointers, plus transport
		struct AudioBlock
		{
			std::span<const float* const> inputs;
			std::span<float* const> outputs;
			uint32_t numSamples = 0;
			bool hasBpm = false;
			double bpm = 0.0;
			bool hasPpq = false;
			double ppqPosition = 0.0;
			bool isPlaying = false;
			synthLib::HostLoop loop;	// the host's loop, when it plays one
			bool nonRealtime = false;	// an offline render
		};
		struct BinaryDataRef
		{
			uint32_t listSize = 0;
			const char** originalFileNames = nullptr;
			const char** namedResourceList = nullptr;
			const char* (*getNamedResourceFunc)(const char*, int&) = nullptr;
		};

		struct Properties
		{
			const std::string name;
			const std::string vendor;
			const bool isSynth;
			const bool wantsMidiInput;
			const bool producesMidiOut;
			const bool isMidiEffect;
			const std::string plugin4CC;
			const std::string lv2Uri;
			BinaryDataRef binaryData;
		};

		Processor(const BusesProperties& _busesProperties, Properties _properties);
		virtual ~Processor();

		const BusesProperties& getBusesProperties() const { return m_busesProperties; }

		void addMidiEvent(const synthLib::SMidiEvent& _ev);

	    Controller& getController();

		// where the product's controller registers its parameters (Controller::registerParams)
		ParameterHost& getParameterHost() { return *m_parameterHost; }
		// tells the host to re-read every parameter after a program change (updateHostDisplay with programChanged)
		void notifyHostProgramChanged();
		// tells the host that the plugin's state changed outside its parameters, so that a project saves it
		void notifyHostStateChanged();
		bool isPluginValid() { return getPlugin().isValid(); }

		synthLib::Plugin& getPlugin();

		ProgramChangeRouter& getProgramChangeRouter() { return m_programChangeRouter; }

		// The upstream processor keeps the product-specific constructor in
		// newDevice(); createDevice() supplies the common parameter set.
		virtual synthLib::Device* createDevice();
		virtual synthLib::Device* newDevice(const synthLib::DeviceCreateParams& _params) = 0;
		virtual bridgeClient::RemoteDevice* createRemoteDevice(const synthLib::DeviceCreateParams& _params);
		virtual void getRemoteDeviceParams(synthLib::DeviceCreateParams& _params) const;
		virtual bridgeClient::RemoteDevice* createRemoteDevice();
		synthLib::Device* createDevice(DeviceType _type);

		bool hasController() const
		{
			return m_controller.get();
		}

		virtual bool setLatencyBlocks(uint32_t _blocks);
		uint32_t getCurrentLatency();
		virtual void updateLatencySamples();

		// Telling the host about a latency change means calling back into it, which must not
		// happen from the audio thread - a VST3 host answers restartComponent() by suspending
		// and re-preparing the plugin, re-entering us from inside process(). The audio thread
		// only compares two integers and hands the publishing to the message thread.
		void handleAsyncUpdate();
		void shutdown();

		virtual void saveCustomData(std::vector<uint8_t>& _targetBuffer);
		virtual void saveChunkData(baseLib::BinaryStream& s);
		virtual bool getStateForSaving(std::vector<uint8_t>& _state);
		virtual bool loadCustomData(const std::vector<uint8_t>& _sourceBuffer);
		virtual void loadChunkData(baseLib::ChunkReader& _cr);

		void readGain(baseLib::BinaryStream& _s);

		template<size_t N> void applyOutputGain(std::array<float*, N>& _buffers, const size_t _numSamples)
		{
			applyGain(_buffers, _numSamples, getOutputGain());
		}

		template<size_t N> static void applyGain(std::array<float*, N>& _buffers, const size_t _numSamples, const float _gain)
		{
			if(_gain == 1.0f)
				return;

			if(!_numSamples)
				return;

			for (float* buf : _buffers)
			{
				if (buf)
				{
					for (size_t i = 0; i < _numSamples; ++i)
						buf[i] *= _gain;
				}
			}
		}
		
		float getOutputGain() const { return m_outputGain; }
		void setOutputGain(const float _gain) { m_outputGain = _gain; }
		
		bool setDspClockPercent(uint32_t _percent = 100);
		uint32_t getDspClockPercent() const;
		uint64_t getDspClockHz() const;
		bool canModifyDspClock() const;
		bool usesResampler() const;

		bool setPreferredDeviceSamplerate(float _samplerate);
		float getPreferredDeviceSamplerate() const;
		std::vector<float> getDeviceSupportedSamplerates() const;
		std::vector<float> getDevicePreferredSamplerates() const;

		void setResamplerMode(synthLib::Resampler::Mode _mode);
		synthLib::Resampler::Mode getResamplerMode() const { return m_resamplerMode; }

		// See synthLib::Device::canResetOnTransport(). Saved per instance, on unless the user turned it off
		bool canResetOnTransport() const;
		void setResetOnTransport(bool _enabled);
		bool getResetOnTransport() const { return m_resetOnTransport; }

		float getHostSamplerate() const { return m_hostSamplerate; }

		const Properties& getProperties() const { return m_properties; }

		// Framework features a plugin can leave out. Set them in the plugin's constructor before getController(): with
		// MIDI learn off no translator is created, and a disabled feature's saved state is neither written nor read.
		struct Features
		{
			bool lockRegions = true; // "Lock region" in the context menus
			bool physicalMidiPorts = true; // MIDI devices opened by the plugin itself
			bool midiRoutingMatrix = true; // user-editable routing between device, editor, host and MIDI ports
			bool midiLearn = true;
			bool dspBridge = true; // running the device on a remote DSP bridge server
		};
		void setFeatures(const Features& _features);
		const Features& getFeatures() const { return m_features; }

		virtual void processBpm(float _bpm) {}

		bool rebootDevice();
		// The reboot the user asks for: the product first looks for firmware images it has not listed yet, a ROM copied
		// into the ROM folder after the plugin was loaded for example
		bool rescanFirmwareAndReboot();

		// An optional voice expansion board of the hardware. It is saved with the plugin state, the device gets it as bit 0
		// of customData and is created again when it changes
		bool isVoiceExpansionEnabled() const { return m_voiceExpansion; }
		void setVoiceExpansion(bool _enabled);

		struct FirmwareChunk
		{
			char id[5];
			uint32_t version = 1;
			std::function<void(baseLib::BinaryStream&, uint32_t)> write;
			std::function<std::optional<uint32_t>(baseLib::BinaryStream&, uint32_t)> find;
		};
		void setFirmwareImages(std::vector<std::string> _names, FirmwareChunk _chunk);
		const std::vector<std::string>& getFirmwareNames() const { return m_firmwareNames; }
		uint32_t getFirmwareIndex() const { return m_firmwareIndex; }
		bool selectFirmware(uint32_t _index);
		baseLib::Event<uint32_t> evFirmwareChanged;

		auto& getMidiPorts() { return m_midiPorts; }
		auto& getSkinVariables() { return m_skinVariables; }
		auto& getMidiNotifier() { return m_midiNotifier; }
		// the message-thread queue of the processor, which outlives every editor: work an editor posts that may
		// destroy the editor itself (switching skins) goes here
		MainThreadQueue& getMainThreadQueue() { return m_mainThread; }

		static std::optional<std::pair<const char*, uint32_t>> findResource(const BinaryDataRef& _binaryData, const std::string& _filename);
		std::optional<std::pair<const char*, uint32_t>> findResource(const std::string& _filename) const;

		std::string getDataFolder(bool _useFxFolder = false) const;
		// Where the plug-in writes its own data: the config folder (settings, MIDI matrix presets, MIDI learn) and
		// the patch manager's database. The data folder, unless a frontend keeps a build's writes apart from it.
		// ROMs and skins are read from the data folder either way
		virtual std::string getUserDataFolder(bool _useFxFolder = false) const;
		std::string getPublicRomFolder() const;
		std::string getConfigFolder(bool _useFxFolder = false) const;
		std::string getPatchManagerDataFolder(bool _useFxFolder = false) const;
		std::string getConfigFile(bool _useFxFolder = false) const;
		std::string getProductName(bool _useFxName = false) const;

		void getPluginDesc(bridgeLib::PluginDesc& _desc) const;

		void setDeviceType(DeviceType _type, bool _forceChange = false);
		void setRemoteDevice(const std::string& _host, uint32_t _port);
		const auto& getRemoteDeviceHost() const { return m_remoteHost; }
		const auto& getRemoteDevicePort() const { return m_remotePort; }

		auto getDeviceType() const { return m_deviceType; }

		const synthLib::MidiRoutingMatrix& getMidiRoutingMatrix() const { return m_midiRoutingMatrix; }
		synthLib::MidiRoutingMatrix& getMidiRoutingMatrix() { return m_midiRoutingMatrix; }

		MidiLearnTranslator* getMidiLearnTranslator() { return m_midiLearnTranslator.get(); }

		std::string getMidiLearnFolder() const;
		void saveDefaultMidiLearnPreset();
		void loadDefaultMidiLearnPreset();

	protected:
		void destroyController();

		// Looks for the firmware images again, appends the ones not listed yet and returns their names. A listed image
		// keeps its index, so the selected one stays selected. Called on the message thread
		virtual std::vector<std::string> findNewFirmwareImages() { return {}; }

	public:
		// what the framework audio processor's host side called; the product's adapter calls these
		void prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock);
		void releaseResources();
		// the output map of buses declared mono; every bus of this frontend is a stereo pair, so there is none
		void prepareOutputMap(int) {}

		void getStateInformation(std::vector<uint8_t>& _destData);
		virtual void setStateInformation(const void* _data, int _sizeInBytes);
		virtual void getCurrentProgramStateInformation(StateBlock& _destData);
		virtual void setCurrentProgramStateInformation(const void* data, int sizeInBytes);
		std::string getName() const;
		bool acceptsMidi() const;
		bool producesMidi() const;
		bool isMidiEffect() const;
		// processBlock: audio plus the host MIDI in, replaced by the MIDI out on return
		void processAudio(const AudioBlock& _block, std::vector<synthLib::SMidiEvent>& _midi);
		void processAudioBypassed(const AudioBlock& _block, std::vector<synthLib::SMidiEvent>& _midi);

		// what the host reads: latency in samples, and a pending "re-read every parameter" request
		uint32_t getLatencySamples() const { return m_latencySamples; }
		bool consumeHostDisplayUpdate() { return m_hostDisplayUpdatePending.exchange(false); }
		bool consumeHostStateChanged() { return m_hostStateChangedPending.exchange(false); }
		double getSampleRate() const { return m_sampleRate; }
		HostAudioWorkgroup& getHostAudioWorkgroup() { return m_hostAudioWorkgroup; }
		// whether the host renders offline (the last block's transport said so); read by the editor on the message thread
		bool isNonRealtime() const { return m_nonRealtimeBlock.load(std::memory_order_relaxed); }
		int getBlockSize() const { return m_blockSize; }
		// what the host's setRateAndBufferSizeDetails did: the adapter calls it before prepareToPlay
		void setPlaybackConfig(const double _sampleRate, const int _blockSize)
		{
			m_sampleRate = _sampleRate;
			m_blockSize = _blockSize;
			if(!m_properties.isSynth)
				m_monoInput.assign(static_cast<size_t>(std::max(0, _blockSize)), 0.0f);
		}

	public:
		// ---- Audio capture (for automated audio verification, driven by the MCP server) ----
		struct AudioCaptureResult
		{
			bool valid = false;			// a capture buffer existed
			bool started = false;		// recording actually began (a note arrived, if armed on note)
			uint32_t frames = 0;		// number of captured frames
			uint32_t channels = 0;
			double sampleRate = 0.0;
			float peak = 0.0f;			// absolute peak across the capture (≈0 means the device was silent)
			float rms = 0.0f;
		};

		// Record the main stereo output into a pre-allocated, hard-capped buffer. _maxFrames is clamped to the
		// capacity (~30s, allocated in prepareToPlay) so a capture that is never stopped cannot run unbounded.
		// If _armOnNote, recording begins on the next played note-on instead of immediately.
		void startAudioCapture(uint32_t _maxFrames, bool _armOnNote);
		// Stop capture, write the captured audio to a 16-bit WAV at _wavPath, and return level stats.
		AudioCaptureResult stopAudioCapture(const std::string& _wavPath);
		bool isAudioCaptureActive() const;
		// levels of the output channels, for meters in skins
		AudioLevels& getOutputLevels() { return m_outputLevels; }

		uint32_t getAudioCaptureCapacityFrames() const { return static_cast<uint32_t>(m_captureBuffer.getNumSamples()); }

		// ---- Test input (for automated verification of effects and audio inputs, driven by the MCP server) ----
		struct TestInputResult
		{
			bool valid = false;				// the file was read and plays now
			std::string error;				// why not
			uint32_t frames = 0;			// length of the file, at its own rate
			uint32_t channels = 0;			// of the file
			double fileSampleRate = 0.0;
		};

		// Feed a WAV or AIFF file into the audio inputs instead of what the host sends, converted to the host sample
		// rate while it plays, so that a host that tells its rate only later or changes it gets it right too. A mono
		// file feeds every input. Once a file without _loop has ended the inputs stay silent until stopTestInput
		// gives them back to the host.
		TestInputResult startTestInput(const std::string& _path, bool _loop);
		// Returns false if there was no test input
		bool stopTestInput();

	private:
#if !SYNTHLIB_DEMO_MODE
		void setState(const void *_data, size_t _sizeInBytes);
#endif

	public:
		virtual int getNumPrograms();
		virtual int getCurrentProgram();
		virtual void setCurrentProgram(int _index);
		virtual const ProgramName getProgramName(int _index);
		virtual void changeProgramName(int _index, const ProgramName& _newName);

		virtual double getTailLengthSeconds() const;
	private:
		//==============================================================================
		virtual Controller *createController() = 0;

	    std::unique_ptr<Controller> m_controller{};
		std::unique_ptr<ParameterHost> m_parameterHost;

		synthLib::DeviceError getDeviceError() const { return m_deviceError; }
		void replaceInvalidDevice(const synthLib::Device* _device);

		void onDeviceInvalid(synthLib::Device* _device);

		// A device that failed to start: records the error and, unless the host has no desktop, shows it two
		// seconds later; for missing firmware the message names the ROM folder, which OK creates and reveals.
		// _debugText is appended to that message (a frontend's diagnostics in debug builds)
		void reportDeviceError(const synthLib::DeviceException& _e, const std::string& _debugText);

	protected:
		synthLib::DeviceError m_deviceError = synthLib::DeviceError::None;
		// Guards the lazy creation of m_device/m_plugin in getPlugin(). Without it, two concurrent
		// first-callers (e.g. the audio thread and an MCP request thread) both see m_plugin == null during
		// the seconds-long device boot and both run m_device.reset(createDevice()), so the second reset
		// destroys the device the first is still booting - a use-after-free that corrupts the heap.
		std::mutex m_deviceCreateMutex;
		std::unique_ptr<synthLib::Device> m_device;
		std::unique_ptr<synthLib::Plugin> m_plugin;
		std::vector<synthLib::SMidiEvent> m_midiOut;

	private:
		void addHostMidiFeedback(const synthLib::SMidiEvent& _event);

		const BusesProperties m_busesProperties;
		const Properties m_properties;
		Features m_features;
		uint32_t m_latencySamples = 0;
		std::atomic<bool> m_hostDisplayUpdatePending{false};
		std::atomic<bool> m_hostStateChangedPending{false};
		double m_sampleRate = 0.0;
		int m_blockSize = 0;
		std::atomic<bool> m_asyncUpdatePending{false};
		std::atomic<float> m_outputGain{1.0f};
		std::atomic<float> m_inputGain{1.0f};
		uint32_t m_dspClockPercent = 100;
		bool m_voiceExpansion = false;
		bool m_deviceVoiceExpansion = false;	// the voice expansion the current device was created with
		std::vector<std::string> m_firmwareNames;
		FirmwareChunk m_firmwareChunk{};
		uint32_t m_firmwareIndex = 0;
		float m_preferredDeviceSamplerate = 0.0f;
		synthLib::Resampler::Mode m_resamplerMode = synthLib::Resampler::Mode::MameHq;
		bool m_resetOnTransport = true;
		float m_hostSamplerate = 0.0f;
		MidiPorts m_midiPorts;
		SkinVariables m_skinVariables;
		MidiNotifier m_midiNotifier;
		BypassBuffer m_bypassBuffer;
		DeviceType m_deviceType = DeviceType::Local;
		std::string m_remoteHost;
		uint32_t m_remotePort = 0;
		bridgeLib::SessionId m_remoteSessionId;
		std::atomic<uint32_t> m_reportedLatency{0};	// written on the main thread, read on the audio thread
		synthLib::MidiRoutingMatrix m_midiRoutingMatrix;
		std::string m_programName;
		std::unique_ptr<MidiLearnTranslator> m_midiLearnTranslator;
		ProgramChangeRouter m_programChangeRouter;
		HostAudioWorkgroup m_hostAudioWorkgroup;
		std::atomic<bool> m_shutdown{false};
		std::atomic<uint32_t> m_midiInputCalls{0};
		std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);

		// Host MIDI feedback queue (filled from parameter listeners, drained in processBlock)
		std::mutex m_hostFeedbackMutex;
		std::vector<synthLib::SMidiEvent> m_hostFeedbackQueue;

		// ---- Audio capture state (see startAudioCapture). The buffer is allocated once per sample rate in
		// prepareToPlay and only written by the audio thread while Recording, so start/stop are lock-free. ----
		enum class CaptureState { Idle, Armed, Recording, Done };
		void captureAudioBlock(const AudioBlock& _block);
		void audioCaptureCheckArm(const synthLib::SMidiEvent& _ev);
		static constexpr int g_captureChannels = 2;
		CaptureBuffer m_captureBuffer;
		std::atomic<CaptureState> m_captureState{CaptureState::Idle};
		std::atomic<int> m_capturePos{0};
		std::atomic<int> m_captureMaxFrames{0};
		std::atomic<bool> m_captureStarted{false};

		AudioLevels m_outputLevels;

		// ---- Test input state (see startTestInput). The audio thread takes the current one with std::atomic_load
		// and never blocks. A replaced one waits in m_testInputPrev, so that the audio thread does not free it ----
		struct TestInput
		{
			std::vector<std::vector<float>> audio;	// the file as it is, per channel
			double sampleRate = 0.0;			// of the file
			bool loop = false;
			std::atomic<double> pos{0.0};		// in the file, fractional when the host runs at another rate
		};
		void injectTestInput(const AudioBlock& _block, std::vector<std::vector<float>>& _inputs) const;
		std::shared_ptr<TestInput> m_testInput;
		std::shared_ptr<TestInput> m_testInputPrev;
		std::atomic<bool> m_nonRealtimeBlock{false};
		std::vector<float> m_monoInput;	// an effect's mono input, played on both device inputs; audio thread only
		std::vector<std::vector<float>> m_testInputScratch;	// the inputs while a test input plays, audio thread only

		// last, so that it is destroyed first and drops work still posted to the message thread
		MainThreadQueue m_mainThread;
	};
}
