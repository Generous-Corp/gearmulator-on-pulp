#include "rml_inplace_editor.h"

#include "rml_elem_tree.h"	// helper
#include "rml_listener.h"
#include "rml_tree.h"		// touchDom

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Event.h>

namespace pulpPatchManagerUi::rml
{
	bool InplaceEditor::anyOpen()
	{
		return s_open > 0;
	}

	void InplaceEditor::open(Rml::Element* _parent, const std::string& _initialValue, ChangeCallback _changeCallback)
	{
		if (_parent)
			new InplaceEditor(_parent, _initialValue, std::move(_changeCallback));
	}

	InplaceEditor::InplaceEditor(Rml::Element* _parent, const std::string& _initialValue, ChangeCallback _changeCallback)
	: m_initialValue(_initialValue)
	, m_changeCallback(std::move(_changeCallback))
	{
		const auto parentPos = _parent->GetProperty<Rml::Style::Position>("position");
		if (parentPos != Rml::Style::Position::Absolute && parentPos != Rml::Style::Position::Relative)
			_parent->SetProperty(Rml::PropertyId::Position, Rml::Property(Rml::Style::Position::Relative));

		auto input = _parent->GetOwnerDocument()->CreateElement("input");
		input->SetAttribute("type", "text");
		input->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::Inline));
		input->SetProperty(Rml::PropertyId::Position, Rml::Property(Rml::Style::Position::Absolute));
		input->SetProperty(Rml::PropertyId::Left, Rml::Property(0.0f, Rml::Unit::PX));
		input->SetProperty(Rml::PropertyId::Top, Rml::Property(0.0f, Rml::Unit::PX));
		input->SetProperty(Rml::PropertyId::Width, Rml::Property(100.0f, Rml::Unit::PERCENT));
		input->SetProperty(Rml::PropertyId::Height, Rml::Property(100.0f, Rml::Unit::PERCENT));

		m_input = dynamic_cast<Rml::ElementFormControlInput*>(_parent->AppendChild(std::move(input)));
		if (!m_input)
		{
			delete this;
			return;
		}
		m_input->SetAttribute("data-pm", "editor");
		++s_open;
		m_input->SetValue(_initialValue);
		touchDom();

		LambdaListener::add(m_input, Rml::EventId::Submit, [this](Rml::Event&) { onSubmit(); });
		LambdaListener::add(m_input, Rml::EventId::Blur, [this](Rml::Event&) { onBlur(); });
		LambdaListener::add(m_input, Rml::EventId::Change, [this](Rml::Event& _event) { onChange(_event); });
		LambdaListener::add(m_input, Rml::EventId::Keydown, [this](Rml::Event& _event) { onKeyDown(_event); });

		m_input->Focus();
		m_input->SetSelectionRange(0, static_cast<int>(_initialValue.size()));
	}

	InplaceEditor::~InplaceEditor()
	{
		deleteInputElement();
	}

	void InplaceEditor::onSubmit()
	{
		if (!m_input)
			return;
		const auto v = m_input->GetValue();
		auto cb = m_changeCallback;
		const auto changed = v != m_initialValue;
		close();
		if (changed)
			cb(v);
	}

	void InplaceEditor::onBlur()
	{
		close();
	}

	void InplaceEditor::onChange(const Rml::Event& _event)
	{
		if (_event.GetParameter("linebreak", false))
			onSubmit();
	}

	void InplaceEditor::onKeyDown(Rml::Event& _event)
	{
		const auto key = helper::getKeyIdentifier(_event);
		if (key == Rml::Input::KI_ESCAPE)
		{
			_event.StopPropagation();
			close();
		}
		else if (key == Rml::Input::KI_RETURN || key == Rml::Input::KI_NUMPADENTER)
		{
			_event.StopPropagation();
			onSubmit();
		}
	}

	void InplaceEditor::deleteInputElement()
	{
		if (!m_input)
			return;
		auto* input = m_input;
		m_input = nullptr;
		--s_open;
		touchDom();
		if (auto* parent = input->GetParentNode())
			parent->RemoveChild(input);
	}

	void InplaceEditor::close()
	{
		if (!m_input)
			return;
		// removing the input fires its blur, which lands here again with m_input already cleared;
		// deletion waits until the listeners that called us have returned
		deleteInputElement();
		Delayed::schedule(0.0, [this] { delete this; });
	}
}
