#pragma once

// "Scanning..." while the database loads, else "<N> Patches[, <M> selected]",
// empty when both are 0 (spec 5). Mirrors patchManagerRml::Status.

#include <cstdint>
#include <string>

#include "data_model.h"

namespace pulpPatchManagerUi
{
	class Status
	{
	public:
		explicit Status(DataModel& _model) : m_model(_model) {}

		void setScanning(const bool _scanning)
		{
			if (m_isScanning == _scanning)
				return;
			m_isScanning = _scanning;
			updateText();
		}

		void setListStatus(const uint32_t _selected, const uint32_t _total)
		{
			if (m_listSelected == _selected && m_listTotal == _total)
				return;
			m_listSelected = _selected;
			m_listTotal = _total;
			updateText();
		}

	private:
		void updateText() const
		{
			if (m_isScanning)
			{
				m_model.setStatus("Scanning...");
			}
			else if (m_listSelected > 0 || m_listTotal > 0)
			{
				std::string t = std::to_string(m_listTotal) + " Patches";
				if (m_listSelected > 0)
					t += ", " + std::to_string(m_listSelected) + " selected";
				m_model.setStatus(t);
			}
			else
			{
				m_model.setStatus({});
			}
		}

		DataModel& m_model;
		bool m_isScanning = false;
		uint32_t m_listSelected = 0;
		uint32_t m_listTotal = 0;
	};
}
