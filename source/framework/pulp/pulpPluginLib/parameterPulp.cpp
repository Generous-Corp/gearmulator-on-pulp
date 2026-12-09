// pluginLib::Parameter for the Pulp lane (see shadow/jucePluginLib/parameter.h). The value logic is
// parameter.cpp's; what the original framework's RangedAudioParameter and the framework's Value type supplied is done here:
// - the stored value, whose listener (sendToSynth, onValueChanged) runs asynchronously on the
//   message thread, coalesced, as the framework's Value type's does,
// - the normalised range: linear between the description's start and end, snapped to the step
//   (the step, or 1 for discrete and boolean parameters),
// - rounding as the framework's roundToInt type: to nearest, ties to even (measured, see parameterrounding.h),
// - host notification and gestures through Parameter::Host.

#include "jucePluginLib/parameter.h"

#include "jucePluginLib/controller.h"
#include "jucePluginLib/parameterrounding.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace pluginLib
{
	namespace
	{
		std::set<Parameter*> g_aliveParameters;

		int roundToInt(const float _v)
		{
			return roundToIntLikeJuce(_v);
		}
	}

	Parameter::Parameter(Controller& _controller, const Description& _desc, const uint8_t _partNum, const int _uniqueId, const PartFormatter& _partFormatter)
		: m_controller(_controller)
		, m_desc(_desc)
		, m_part(_partNum)
		, m_uniqueId(_uniqueId)
		, m_id(genId(_desc, _partNum, _uniqueId))
		, m_name(_partFormatter(_partNum, _desc.isNonPartSensitive()) + " " + _desc.displayName)
	{
		m_rangeStart = static_cast<float>(m_desc.range.getStart());
		m_rangeEnd = static_cast<float>(m_desc.range.getEnd());
		m_interval = m_desc.step ? static_cast<float>(m_desc.step) : (m_desc.isDiscrete || m_desc.isBool ? 1.0f : 0.0f);

		m_value = static_cast<int>(m_rangeStart);

		g_aliveParameters.insert(this);
	}

	Parameter::~Parameter()
	{
		g_aliveParameters.erase(this);
	}

	std::string Parameter::genId(const Description& d, const int part, const int uniqueId)
	{
		char buf[64];
		if (uniqueId > 0)
			snprintf(buf, sizeof(buf), "%d_%d_%d_%d", static_cast<int>(d.page), part, d.index, uniqueId);
		else
			snprintf(buf, sizeof(buf), "%d_%d_%d", static_cast<int>(d.page), part, d.index);
		return buf;
	}

	float Parameter::convertTo0to1(const float _value) const
	{
		const auto length = m_rangeEnd - m_rangeStart;
		if (length <= 0.0f)
			return 0.0f;
		return std::clamp((_value - m_rangeStart) / length, 0.0f, 1.0f);
	}

	float Parameter::convertFrom0to1(const float _normalised) const
	{
		auto v = m_rangeStart + (m_rangeEnd - m_rangeStart) * std::clamp(_normalised, 0.0f, 1.0f);
		if (m_interval > 0.0f)
			v = m_rangeStart + m_interval * std::floor((v - m_rangeStart) / m_interval + 0.5f);
		return std::clamp(v, m_rangeStart, m_rangeEnd);
	}

	int Parameter::getNumSteps() const
	{
		if (m_interval > 0.0f)
			return static_cast<int>((m_rangeEnd - m_rangeStart) / m_interval) + 1;
		return 0x7fffffff;	// continuous
	}

	void Parameter::setStoredValue(const int _value)
	{
		// The framework's Value type starts out holding the range start as a floating-point number and compares with the type, so
		// the first integer stored is a change even when it is the range start. That first change is what
		// sendToSynth() takes as the initial update, and everything after it reaches the synth; a parameter that
		// ignored it would drop its first real change instead (the soft knob values a program change derives)
		const bool first = m_storedValueUntouched.exchange(false);

		if (_value == m_value && !first)
			return;
		m_value = _value;

		if (m_valueChangePending.exchange(true))
			return;

		m_mainThread.post([this] { deliverValueChange(); });
	}

	void Parameter::deliverValueChange()
	{
		// A derived value that differs from what the synth has is held for a moment before it is sent. A soft knob that is
		// rebound takes its target's value at that moment, which is still the old one while the synth's answers are
		// arriving, and the right value follows within a few milliseconds; sending the stale one in between writes it to
		// the synth, whose saved state lists what was sent. Stores that arrive meanwhile join the same notification.
		if (m_lastValueOrigin == Origin::Derived && !m_derivedHeld && m_lastValue != NoValue && static_cast<int>(m_value) != m_lastValue)
		{
			m_derivedHeld = true;
			m_mainThread.postDelayed(DerivedSettleMs, [this] { deliverValueChange(); });
			return;
		}
		m_derivedHeld = false;
		m_valueChangePending = false;
		sendToSynth(m_lastValueOrigin);
		onValueChanged(this);
	}

    void Parameter::setDerivedValue(const int _value)
    {
		const int newValue = clampValue(_value);

		if (newValue == m_lastValue)
			return;

		m_lastValue = newValue;
		m_lastValueOrigin = Origin::Derived;

		setStoredValue(newValue);
	}

    void Parameter::sendToSynth(const Origin _origin)
    {
		const auto value = m_value;

		if (value == m_lastValue)
			return;

		// ignore initial update
		if (m_lastValue != NoValue)
		{
			if(m_rateLimit)
				sendParameterChangeDelayed(value, _origin);
			else
				sendParameterChangeNow(value, _origin);
		}

		m_lastValue = value;
    }

	void Parameter::sendParameterChangeNow(const ParamValue _value, const Origin _origin)
	{
		m_lastSendTime = milliseconds();
		m_controller.sendParameterChange(*this, _value, _origin);
	}

    uint64_t Parameter::milliseconds()
    {
		const auto t = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch());
		return static_cast<uint64_t>(t.count());
    }

	void Parameter::scheduleTimer(const uint64_t _delayMs)
	{
		m_mainThread.postDelayed(static_cast<uint32_t>(_delayMs), [this]
		{
			if (g_aliveParameters.count(this))
				sendPendingParameterChange();
		});
	}

	void Parameter::sendParameterChangeDelayed(const ParamValue _value, Origin _origin)
	{
		const auto now = milliseconds();
		const auto elapsed = now - m_lastSendTime;

		if(elapsed >= m_rateLimit)
		{
			m_pendingChange.store(PendingChange{}, std::memory_order_release);
			sendParameterChangeNow(_value, _origin);
		}
		else
		{
			PendingChange next{};
			next.value = _value;
			next.origin = static_cast<uint8_t>(_origin);
			next.hasPending = true;

			const auto prev = m_pendingChange.exchange(next, std::memory_order_acq_rel);
			if (!prev.hasPending)
				scheduleTimer(m_rateLimit - elapsed);
		}
    }

	void Parameter::sendPendingParameterChange()
	{
		const auto snap = m_pendingChange.load(std::memory_order_acquire);
		if (!snap.hasPending)
			return;

		if(m_rateLimit)
		{
			const auto elapsed = milliseconds() - m_lastSendTime;
			if(elapsed < m_rateLimit)
			{
				scheduleTimer(m_rateLimit - elapsed);
				return;
			}
		}

		PendingChange expected = snap;
		if (m_pendingChange.compare_exchange_strong(expected, PendingChange{}, std::memory_order_acq_rel))
			sendParameterChangeNow(snap.value, static_cast<Origin>(snap.origin));
		else
			scheduleTimer(m_rateLimit ? m_rateLimit : 1);
	}

    int Parameter::clampValue(const int _value) const
    {
		return roundToInt(std::clamp(static_cast<float>(_value), m_rangeStart, m_rangeEnd));
    }

    void Parameter::setValueNotifyingHost(const float _value, const Origin _origin)
    {
		ScopedChangeGesture g(*this, _origin);
		setUnnormalizedValue(roundToInt(convertFrom0to1(_value)), _origin);
		notifyHost(_value);
	}

    void Parameter::setUnnormalizedValueNotifyingHost(const float _value, const Origin _origin)
    {
		ScopedChangeGesture g(*this, _origin);
		setUnnormalizedValue(roundToInt(_value), _origin);
		notifyHost(convertTo0to1(_value));
    }

    void Parameter::setUnnormalizedValueNotifyingHost(const int _value, const Origin _origin)
    {
		ScopedChangeGesture g(*this, _origin);
		setUnnormalizedValue(_value, _origin);
		notifyHost(convertTo0to1(static_cast<float>(_value)));
    }

    void Parameter::setRateLimitMilliseconds(const uint32_t _ms)
    {
	    m_rateLimit = _ms;
    }

    void Parameter::setLinkState(const ParameterLinkType _type)
    {
		const auto prev = m_linkType;
		m_linkType = static_cast<ParameterLinkType>(m_linkType | _type);
		if(m_linkType != prev)
			onLinkStateChanged(this, m_linkType);
    }

    void Parameter::clearLinkState(const ParameterLinkType _type)
    {
		const auto prev = m_linkType;
		m_linkType = static_cast<ParameterLinkType>(m_linkType & ~_type);
		if(m_linkType != prev)
			onLinkStateChanged(this, m_linkType);
    }

    void Parameter::pushChangeGesture()
    {
		if (!getDescription().isPublic)
			return;
		if(!m_changeGestureCount && m_host)
			m_host->beginGesture(*this);
		++m_changeGestureCount;
    }

    void Parameter::popChangeGesture()
    {
		if (!getDescription().isPublic)
			return;

		assert(m_changeGestureCount > 0);
		--m_changeGestureCount;

		if(!m_changeGestureCount)
		{
			// Flush any pending rate-limited parameter value when gesture ends
			sendPendingParameterChange();
			if (m_host)
				m_host->endGesture(*this);
		}
	}

    bool Parameter::requiresGesture(const Origin _origin)
    {
	    switch (_origin)
	    {
	    case Origin::Unknown:
	    case Origin::Ui:
			return true;
	    default:
			return false;
	    }
    }

    bool Parameter::isMetaParameter() const
    {
	    return !m_derivedParameters.empty();
    }

    void Parameter::setValue(const float _newValue)
	{
		if(m_notifyingHost)
			return;

		setUnnormalizedValue(roundToInt(convertFrom0to1(_newValue)), Origin::HostAutomation);
	}

    void Parameter::setUnnormalizedValue(const int _newValue, const Origin _origin)
    {
		if (m_changingDerivedValues)
			return;

		m_lastValueOrigin = _origin;
		setStoredValue(clampValue(_newValue));

		if(_origin != Origin::Derived)
			sendToSynth(_origin);

		forwardToDerived(_newValue);
    }

    void Parameter::setValueFromSynth(const int _newValue, const Origin _origin)
	{
		const auto clampedValue = clampValue(_newValue);
		const auto notifyHost = _origin != Origin::PresetChange;

		if (clampedValue != m_lastValue)
		{
			m_lastValue = clampedValue;
			m_lastValueOrigin = _origin;

			if (notifyHost && getDescription().isPublic)
				setUnnormalizedValueNotifyingHost(clampedValue, _origin);
			else
				setStoredValue(clampedValue);
		}

		forwardToDerived(_newValue);
	}

    void Parameter::forwardToDerived(const int _newValue)
    {
		if (m_changingDerivedValues)
			return;

		m_changingDerivedValues = true;

		for (const auto& p : m_derivedParameters)
			p->setDerivedValue(_newValue);

		m_changingDerivedValues = false;
    }

    void Parameter::notifyHost(const float _value)
    {
		m_notifyingHost = true;
		if (m_host)
			m_host->valueChanged(*this, _value);
		m_notifyingHost = false;
    }

	float Parameter::getValueForText(const std::string& _text) const
	{
		// the list index counts from the range start: signed, so that a negative start does not wrap
		// (textToValue is unsigned; "-128" on a -128..127 parameter parsed as 4294967168 before)
		auto res = static_cast<int>(m_desc.valueList.textToValue(_text));
		if(m_desc.range.getStart() < 0)
			res += m_desc.range.getStart();
		return convertTo0to1(static_cast<float>(res));
	}

	ParamValue Parameter::getDefault() const
	{
		if(m_desc.defaultValue != Description::NoDefaultValue)
			return m_desc.defaultValue;
		return 0;
	}

	std::string Parameter::getValueText(const float _normalisedValue) const
	{
		const auto v = convertFrom0to1(_normalisedValue);
		return m_desc.valueList.valueToText(roundToInt(v) - std::min(0, m_desc.range.getStart()));
	}

	std::string Parameter::getCurrentValueText() const
	{
		return getValueText(getValue());
	}

	std::vector<std::string> Parameter::getAllValueTexts() const
	{
		// one text per step of a discrete parameter, at step i of n the normalised value i / (n - 1)
		std::vector<std::string> texts;
		const auto steps = getNumSteps();
		if (!isDiscrete() && !isBoolean())
			return texts;
		for (int i = 0; i < steps; ++i)
			texts.push_back(getValueText(steps > 1 ? static_cast<float>(i) / static_cast<float>(steps - 1) : 0.0f));
		return texts;
	}

	void Parameter::setLocked(const bool _locked)
	{
		if(m_isLocked == _locked)
			return;

		m_isLocked = _locked;

		onLockedChanged(this, m_isLocked);
	}

	void Parameter::addDerivedParameter(Parameter* _param)
	{
		if (_param == this)
			return;

		for (auto* p : m_derivedParameters)
		{
			_param->m_derivedParameters.insert(p);
			p->m_derivedParameters.insert(_param);
		}

		m_derivedParameters.insert(_param);
		_param->m_derivedParameters.insert(this);
	}

	Parameter::ScopedChangeGesture::ScopedChangeGesture(Parameter& _p, const Origin _origin) : m_parameter(_p), m_origin(_origin)
    {
		if(_p.getDescription().isPublic && requiresGesture(_origin))
		{
			assert(mainThread::isCurrentThread());
		    _p.pushChangeGesture();
		}
    }

    Parameter::ScopedChangeGesture::~ScopedChangeGesture()
    {
		if(m_parameter.getDescription().isPublic && requiresGesture(m_origin))
		{
			assert(mainThread::isCurrentThread());
		    m_parameter.popChangeGesture();
		}
    }
}
