#include "midiPorts.h"

#include "midiDevices.h"

#include "pluginEditor.h"
#include "pluginProcessor.h"

#include "juceRmlUi/rmlElemComboBox.h"
#include "juceRmlUi/rmlEventListener.h"

#include "juceUiLib/editor.h"
#include "juceUiLib/messageBox.h"

namespace
{
	constexpr const char* const g_none = "<none>";

	using jucePluginEditorLib::midiDevices::Device;

	void initComboBox(juceRmlUi::ElemComboBox* _combo, const std::vector<Device>& _entries, const std::string& _selectedEntry)
	{
		int inIndex = 0;

		_combo->addOption(g_none);

		for (size_t i = 0; i < _entries.size(); i++)
		{
			const auto& input = _entries[i];

			if (input.identifier == _selectedEntry)
				inIndex = static_cast<int>(i) + 1;

			_combo->addOption(input.name);
		}

		_combo->setSelectedIndex(inIndex, false);
	}

	void refreshComboSelection(juceRmlUi::ElemComboBox* _combo, const std::vector<Device>& _entries, const std::string& _selectedEntry)
	{
		if (!_combo)
			return;

		int index = 0;
		for (size_t i = 0; i < _entries.size(); i++)
		{
			if (_entries[i].identifier == _selectedEntry)
			{
				index = static_cast<int>(i) + 1;
				break;
			}
		}
		_combo->setSelectedIndex(index, false);
	}

	uint32_t createMenu(juceRmlUi::Menu& _menu, const std::vector<Device>& _devices, const std::string& _current, const std::function<void(const std::string&)>& _onSelect)
	{
		_menu.addEntry(g_none, true, _current.empty(), [_onSelect]
		{
			_onSelect({});
		});

		for (const auto& device : _devices)
		{
			_menu.addEntry(device.name, true, device.identifier == _current, [id = device.identifier, _onSelect]
			{
				_onSelect(id);
			});
		}
		return static_cast<uint32_t>(_devices.size());
	}
}

namespace jucePluginEditorLib
{
	MidiPorts::MidiPorts(Editor& _editor, Processor& _processor)
		: m_processor(_processor)
		, m_onSettingsClosed(_editor.onSettingsClosed, [this] { refreshSelection(); })
	{
		m_midiIn  = _editor.findChild<juceRmlUi::ElemComboBox>("MidiIn" , false);
		m_midiOut = _editor.findChild<juceRmlUi::ElemComboBox>("MidiOut", false);

		initInputComboBox(m_processor, m_midiIn);
		initOutputComboBox(m_processor, m_midiOut);
   	}

	void MidiPorts::refreshSelection()
	{
		// a skin without port selection, do not enumerate the devices for nothing
		if (!m_midiIn && !m_midiOut)
			return;

		refreshComboSelection(m_midiIn, midiDevices::getInputs(), midiDevices::getInputId(getMidiPorts()));
		refreshComboSelection(m_midiOut, midiDevices::getOutputs(), midiDevices::getOutputId(getMidiPorts()));
	}

	void MidiPorts::createMidiInputMenu(juceRmlUi::Menu& _menu, pluginLib::MidiPorts& _ports)
	{
		createMenu(_menu, midiDevices::getInputs(), midiDevices::getInputId(_ports), [&_ports](const std::string& _id)
		{
			if(!midiDevices::setInput(_ports, _id))
				showMidiPortFailedMessage(_ports.getProcessor(), "Input");
		});
	}

	void MidiPorts::createMidiOutputMenu(juceRmlUi::Menu& _menu, pluginLib::MidiPorts& _ports)
	{
		createMenu(_menu, midiDevices::getOutputs(), midiDevices::getOutputId(_ports), [&_ports](const std::string& _id)
		{
			if(!midiDevices::setOutput(_ports, _id))
				showMidiPortFailedMessage(_ports.getProcessor(), "Output");
		});
	}

	void MidiPorts::createMidiPortsMenu(juceRmlUi::Menu& _menu, pluginLib::MidiPorts& _ports)
	{
		juceRmlUi::Menu inputs, outputs, ports;

		createMidiInputMenu(inputs, _ports);
		createMidiOutputMenu(outputs, _ports);

		ports.addSubMenu("Input", std::move(inputs));
		ports.addSubMenu("Output", std::move(outputs));

		_menu.addSubMenu("MIDI Ports", std::move(ports));
	}

	void MidiPorts::initInputComboBox(Processor& _processor, juceRmlUi::ElemComboBox* _combo)
	{
		if(!_combo)
			return;

		initComboBox(_combo, midiDevices::getInputs(), midiDevices::getInputId(getMidiPorts(_processor)));

		juceRmlUi::EventListener::Add(_combo, Rml::EventId::Change, [&_processor, _combo](Rml::Event&)
		{
			updateMidiInput(_processor, _combo, _combo->getSelectedIndex());
		});
	}

	void MidiPorts::initOutputComboBox(Processor& _processor, juceRmlUi::ElemComboBox* _combo)
	{
		if(!_combo)
			return;

		initComboBox(_combo, midiDevices::getOutputs(), midiDevices::getOutputId(getMidiPorts(_processor)));

		juceRmlUi::EventListener::Add(_combo, Rml::EventId::Change, [&_processor, _combo](Rml::Event&)
		{
			updateMidiOutput(_processor, _combo, _combo->getSelectedIndex());
		});
	}

	pluginLib::MidiPorts& MidiPorts::getMidiPorts() const
	{
		return getMidiPorts(m_processor);
	}

	pluginLib::MidiPorts& MidiPorts::getMidiPorts(Processor& _processor)
	{
		return _processor.getMidiPorts();
	}

	void MidiPorts::showMidiPortFailedMessage(const char* _name) const
	{
		showMidiPortFailedMessage(m_processor, _name);
	}

	void MidiPorts::showMidiPortFailedMessage(const pluginLib::Processor& _processor, const char* _name)
	{
		genericUI::MessageBox::showOk(genericUI::MessageBox::Icon::Warning, _processor.getProperties().name, 
			std::string("Failed to open Midi ") + _name + ".\n\n"
			"Make sure that the device is not already in use by another program.");
	}

	void MidiPorts::updateMidiInput(int _index) const
	{
		updateMidiInput(m_processor, m_midiIn, _index);
	}

	void MidiPorts::updateMidiInput(Processor& _processor, juceRmlUi::ElemComboBox* _combo, int _index)
	{
	    const auto list = midiDevices::getInputs();

	    if (_index <= 0)
	    {
	        _combo->setSelectedIndex(_index, false);
			midiDevices::setInput(getMidiPorts(_processor), {});
	        return;
	    }

		_index--;

		// an index past the list (a device gone since) gives an empty device, as juce::Array's operator[] did
		const auto newInput = static_cast<size_t>(_index) < list.size() ? list[static_cast<size_t>(_index)] : midiDevices::Device{};

	    if (!midiDevices::setInput(getMidiPorts(_processor), newInput.identifier))
	    {
			showMidiPortFailedMessage(_processor, "Input");
	        _combo->setSelectedIndex(0, false);
	        return;
	    }

	    _combo->setSelectedIndex(_index + 1, false);
	}

	void MidiPorts::updateMidiOutput(const int _index) const
	{
		updateMidiOutput(m_processor, m_midiOut, _index);
	}

	void MidiPorts::updateMidiOutput(Processor& _processor, juceRmlUi::ElemComboBox* _combo, int _index)
	{
	    const auto list = midiDevices::getOutputs();

	    if (_index == 0)
	    {
	        _combo->setSelectedIndex(_index, false);
	        midiDevices::setOutput(getMidiPorts(_processor), {});
	        return;
	    }
	    _index--;
	    const auto newOutput = static_cast<size_t>(_index) < list.size() ? list[static_cast<size_t>(_index)] : midiDevices::Device{};
	    if (!midiDevices::setOutput(getMidiPorts(_processor), newOutput.identifier))
	    {
			showMidiPortFailedMessage(_processor, "Output");
	        _combo->setSelectedIndex(0, false);
	        return;
	    }
	    
	    _combo->setSelectedIndex(_index + 1, false);
	}
}
