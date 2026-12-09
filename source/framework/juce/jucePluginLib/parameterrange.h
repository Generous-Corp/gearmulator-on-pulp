#pragma once

#include <algorithm>

namespace pluginLib
{
	// The value range of a parameter description: start and end inclusive of the end
	// for clipping, as the description files give them. Setting one end past the other
	// moves the other with it.
	class ParameterRange
	{
	public:
		ParameterRange() = default;
		ParameterRange(const int _start, const int _end) : m_start(std::min(_start, _end)), m_end(std::max(_start, _end)) {}

		int getStart() const { return m_start; }
		int getEnd() const { return m_end; }
		int getLength() const { return m_end - m_start; }

		void setStart(const int _start)
		{
			m_start = _start;
			m_end = std::max(m_end, _start);
		}

		void setEnd(const int _end)
		{
			m_end = _end;
			m_start = std::min(m_start, _end);
		}

		// _value limited to start..end
		int clipValue(const int _value) const { return std::clamp(_value, m_start, m_end); }

		bool operator==(const ParameterRange& _other) const { return m_start == _other.m_start && m_end == _other.m_end; }
		bool operator!=(const ParameterRange& _other) const { return !(*this == _other); }

	private:
		int m_start = 0;
		int m_end = 0;
	};
}
