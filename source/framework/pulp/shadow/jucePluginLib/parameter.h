#pragma once

// Pulp-lane shadow of jucePluginLib/parameter.h: the same pluginLib::Parameter without the framework base
// classes. Every member the framework-free callers use keeps its signature; the members framework supplied
// (host-normalised value, host notification, gestures, value texts) are implemented here, and the
// host side is reached through Parameter::Host, which the Pulp parameter host sets at registration.
// The counterpart is pulpPluginLib/parameterPulp.cpp.

#include <atomic>
#include <limits>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

#include "parameterdescription.h"

#include "types.h"

#include "baseLib/event.h"

#include "mainThread.h"

namespace pluginLib
{
	class Controller;

	class Parameter
	{
		friend struct ParameterThreadingTest;	// threadingTest.cpp: the bookkeeping types
    public:
		using PartFormatter = std::function<std::string(uint8_t, bool)>;	// part, non-part-exclusive

		enum class Origin
		{
			Unknown,
			PresetChange,
			Midi,
			HostAutomation,
			Ui,
			Derived
		};

		// what the host sees of a parameter: written by the Pulp parameter host
		class Host
		{
		public:
			virtual ~Host() = default;
			virtual void beginGesture(const Parameter& _parameter) = 0;
			virtual void endGesture(const Parameter& _parameter) = 0;
			virtual void valueChanged(const Parameter& _parameter, float _normalisedValue) = 0;
		};

		baseLib::Event<Parameter*, bool> onLockedChanged;
		baseLib::Event<Parameter*, ParameterLinkType> onLinkStateChanged;
		baseLib::Event<Parameter*> onValueChanged;

		Parameter(Controller& _controller, const Description& _desc, uint8_t _partNum, int _uniqueId, const PartFormatter& _partFormatter);
		virtual ~Parameter();

		Parameter(const Parameter&) = delete;
		Parameter& operator=(const Parameter&) = delete;

        const Description& getDescription() const { return m_desc; }

		uint8_t getPart() const { return m_part; }

		bool isMetaParameter() const;

		ParamValue getUnnormalizedValue() const { return m_value; }
		// true once a value has been stored (by the synth, a preset or a host); until then the value is the range start
		bool hasStoredValue() const { return !m_storedValueUntouched.load(std::memory_order_relaxed); }
		float getValue() const { return convertTo0to1(static_cast<float>(m_value)); }

		void setValue(float _newValue);

		// Stores _value as the parameter's value without the clamp, the derived values or a host notification
		// (setUnnormalizedValue does those); listeners see it as a change with the last origin (sendToSynth and
		// onValueChanged)
		void setStoredValue(int _value);

		void setUnnormalizedValue(int _newValue, Origin _origin);
		void setValueNotifyingHost(float _value, Origin _origin);
		void setUnnormalizedValueNotifyingHost(float _value, Origin _origin);
		void setUnnormalizedValueNotifyingHost(int _value, Origin _origin);

		void setValueFromSynth(int _newValue, Origin _origin);

		bool isDiscrete() const { return m_desc.isDiscrete; }
		bool isBoolean() const { return m_desc.isBool; }
		bool isBipolar() const { return m_desc.isBipolar; }

		float getDefaultValue() const
		{
			return convertTo0to1(static_cast<float>(getDefault()));
		}

		virtual ParamValue getDefault() const;

		std::string getValueText(float _normalisedValue) const;
		std::string getCurrentValueText() const;
		float getValueForText(const std::string& _text) const;
		std::vector<std::string> getAllValueTexts() const;

		void setLocked(bool _locked);
		bool isLocked() const { return m_isLocked; }

		void addDerivedParameter(Parameter* _param);

		int getUniqueId() const { return m_uniqueId; }

		const std::set<Parameter*>& getDerivedParameters() { return m_derivedParameters; }

		Origin getChangeOrigin() const { return m_lastValueOrigin; }

		void setRateLimitMilliseconds(uint32_t _ms);

		void setLinkState(ParameterLinkType _type);
		void clearLinkState(ParameterLinkType _type);

		ParameterLinkType getLinkState() const { return m_linkType; }

		void pushChangeGesture();
		void popChangeGesture();

		static bool requiresGesture(Origin _origin);

		// what the original framework's RangedAudioParameter supplied
		const std::string& getParameterID() const { return m_id; }
		const std::string& getName() const { return m_name; }
		int getParameterIndex() const { return m_hostIndex; }
		int getNumSteps() const;
		float convertTo0to1(float _value) const;
		float convertFrom0to1(float _normalised) const;

		// set by the parameter host when it publishes the parameter
		void setHost(Host* _host, int _hostIndex) { m_host = _host; m_hostIndex = _hostIndex; }

	private:

		struct ScopedChangeGesture
		{
			explicit ScopedChangeGesture(Parameter& _p, Origin _origin);
			~ScopedChangeGesture();

		private:
			Parameter& m_parameter;
			const Origin m_origin;
		};

        static std::string genId(const Description &d, int part, int uniqueId);
		void setDerivedValue(const int _value);
		void sendToSynth(Origin _origin);
		static uint64_t milliseconds();
		void sendParameterChangeNow(ParamValue _value, Origin _origin);
		void sendParameterChangeDelayed(ParamValue _value, Origin _origin);
		void sendPendingParameterChange();
		void scheduleTimer(uint64_t _delayMs);
		void forwardToDerived(const int _newValue);
		void notifyHost(float _value);

		int clampValue(int _value) const;

        Controller& m_controller;
		const Description& m_desc;
		const uint8_t m_part;
		const int m_uniqueId;	// 0 for all unique parameters, > 0 if multiple Parameter instances reference a single synth parameter
		const std::string m_id;
		const std::string m_name;
		float m_rangeStart = 0.0f;
		float m_rangeEnd = 0.0f;
		float m_interval = 0.0f;

		Host* m_host = nullptr;
		int m_hostIndex = -1;

		// Host automation and MIDI learn change a parameter on the audio thread or a MIDI thread, the editor and synth
		// dumps on the main thread, so the bookkeeping of the last change is atomic, as upstream's.
		// unset until the first value arrives - -1 is a valid value, it cannot mark that
		static constexpr int64_t NoValue = std::numeric_limits<int64_t>::min();
		std::atomic<int64_t> m_lastValue{NoValue};
		std::atomic<Origin> m_lastValueOrigin{Origin::Unknown};
		int m_value = 0;
		std::atomic<bool> m_storedValueUntouched{true};	// no value stored yet, see setStoredValue()
		std::set<Parameter*> m_derivedParameters;
		bool m_changingDerivedValues = false;

		uint32_t m_rateLimit = 0;		// milliseconds
		std::atomic<uint64_t> m_lastSendTime{0};

		struct PendingChange
		{
			int value = 0;
			uint8_t origin = 0;      // static_cast<uint8_t>(Origin)
			bool hasPending = false;
			uint16_t _pad = 0;
		};
		static_assert(sizeof(PendingChange) == 8, "PendingChange must be 8 bytes for lock-free atomic");
		static_assert(std::is_trivially_copyable_v<PendingChange>, "PendingChange must be trivially copyable");
		static_assert(std::atomic<PendingChange>::is_always_lock_free, "std::atomic<PendingChange> must be lock-free on this platform");
		std::atomic<PendingChange> m_pendingChange{};

		bool m_isLocked = false;
		ParameterLinkType m_linkType = None;
		uint32_t m_changeGestureCount = 0;
		bool m_notifyingHost = false;

		// The framework's Value type tells its listeners asynchronously, on the message thread, once per batch of changes
		std::atomic<bool> m_valueChangePending{false};
		bool m_derivedHeld = false;	// main thread: a derived value is waiting out DerivedSettleMs
		void deliverValueChange();
		static constexpr uint32_t DerivedSettleMs = 25;
		MainThreadQueue m_mainThread;	// last: destroyed first, dropping a notification still on its way
    };
}
