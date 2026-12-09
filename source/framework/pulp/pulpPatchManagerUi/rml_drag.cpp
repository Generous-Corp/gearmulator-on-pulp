#include "rml_drag.h"

#include <algorithm>

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/Event.h>

namespace pulpPatchManagerUi::rml
{
	namespace
	{
		constexpr const char* g_attrSource = "pm-drag-source";
		constexpr const char* g_attrTarget = "pm-drag-target";

		DragSource*& currentSource()
		{
			static DragSource* s = nullptr;
			return s;
		}

		bool shiftOf(const Rml::Event& _event)
		{
			return _event.GetParameter<bool>("shift_key", false);
		}
	}

	// DragSource

	DragSource::DragSource(Rml::Element* _element)
	{
		if (_element)
			init(_element);
	}

	DragSource::~DragSource()
	{
		release();
	}

	void DragSource::release()
	{
		if (currentSource() == this)
			currentSource() = nullptr;
		m_data.reset();
		if (!m_element)
			return;
		m_element->RemoveEventListener(Rml::EventId::Dragstart, &m_listener);
		m_element->RemoveEventListener(Rml::EventId::Dragend, &m_listener);
		m_element->RemoveAttribute(g_attrSource);
		m_element = nullptr;
	}

	bool DragSource::init(Rml::Element* _element)
	{
		if (m_element || !_element)
			return false;
		m_element = _element;
		m_element->AddEventListener(Rml::EventId::Dragstart, &m_listener);
		m_element->AddEventListener(Rml::EventId::Dragend, &m_listener);
		m_element->SetAttribute(g_attrSource, static_cast<void*>(this));
		return true;
	}

	void DragSource::Listener::ProcessEvent(Rml::Event& _event)
	{
		if (_event.GetTargetElement() != m_owner.m_element)
			return;
		if (_event.GetId() == Rml::EventId::Dragstart)
			m_owner.onDragStart();
		else if (_event.GetId() == Rml::EventId::Dragend)
			m_owner.onDragEnd();
	}

	void DragSource::onDragStart()
	{
		m_data = createDragData();
		currentSource() = m_data ? this : nullptr;
	}

	void DragSource::onDragEnd()
	{
		if (currentSource() == this)
			currentSource() = nullptr;
		m_data.reset();
	}

	DragSource* DragSource::fromElement(const Rml::Element* _element)
	{
		return _element ? static_cast<DragSource*>(_element->GetAttribute<void*>(g_attrSource, nullptr)) : nullptr;
	}

	Rml::Element* DragSource::dragElement(const Rml::Event& _event)
	{
		return static_cast<Rml::Element*>(_event.GetParameter<void*>("drag_element", nullptr));
	}

	DragSource* DragSource::fromEvent(const Rml::Event& _event)
	{
		auto* source = fromElement(dragElement(_event));
		return source && source->getDragData() ? source : nullptr;
	}

	DragSource* DragSource::current()
	{
		return currentSource();
	}

	// DragTarget

	DragTarget::DragTarget(Rml::Element* _element)
	{
		if (_element)
			init(_element);
	}

	DragTarget::~DragTarget()
	{
		release();
	}

	void DragTarget::release()
	{
		if (m_keyRoot)
		{
			m_keyRoot->RemoveEventListener(Rml::EventId::Keydown, &m_keyListener);
			m_keyRoot->RemoveEventListener(Rml::EventId::Keyup, &m_keyListener);
			m_keyRoot = nullptr;
		}
		m_source = nullptr;
		if (!m_element)
			return;
		for (const auto id : {Rml::EventId::Dragover, Rml::EventId::Dragmove, Rml::EventId::Dragout, Rml::EventId::Dragdrop})
			m_element->RemoveEventListener(id, &m_listener);
		m_element->RemoveAttribute(g_attrTarget);
		m_element->SetPseudoClass("dragtarget", false);
		if (!m_locationClass.empty())
			m_element->SetPseudoClass(m_locationClass, false);
		m_element->SetPseudoClass("shift", false);
		m_element = nullptr;
		m_locationClass.clear();
		m_shift = false;
	}

	bool DragTarget::init(Rml::Element* _element)
	{
		if (m_element || !_element)
			return false;
		m_element = _element;
		for (const auto id : {Rml::EventId::Dragover, Rml::EventId::Dragmove, Rml::EventId::Dragout, Rml::EventId::Dragdrop})
			m_element->AddEventListener(id, &m_listener);
		m_element->SetAttribute(g_attrTarget, static_cast<void*>(this));
		m_element->SetPseudoClass("dragtarget", true);
		return true;
	}

	DragTarget* DragTarget::fromElement(const Rml::Element* _element)
	{
		return _element ? static_cast<DragTarget*>(_element->GetAttribute<void*>(g_attrTarget, nullptr)) : nullptr;
	}

	bool DragTarget::canDrop(const Rml::Event& _event, const DragSource* _source)
	{
		if (!_source)
			return false;
		if (const auto* files = dynamic_cast<const FileDragData*>(_source->getDragData()))
			return !files->files.empty() && canDropFiles(_event, files->files);
		return true;
	}

	bool DragTarget::canDropFiles(const Rml::Event&, const std::vector<std::string>&)
	{
		return false;
	}

	void DragTarget::Listener::ProcessEvent(Rml::Event& _event)
	{
		switch (_event.GetId())
		{
		case Rml::EventId::Dragover:	m_owner.onDragOver(_event); break;
		case Rml::EventId::Dragmove:	m_owner.onDragMove(_event); break;
		case Rml::EventId::Dragout:		m_owner.onDragOut(_event); break;
		case Rml::EventId::Dragdrop:	m_owner.onDragDrop(_event); break;
		case Rml::EventId::Keydown:
		case Rml::EventId::Keyup:		m_owner.onKey(_event); break;
		default: break;
		}
	}

	void DragTarget::onDragOver(const Rml::Event& _event)
	{
		// the hover chain sends dragover to every ancestor; each target answers for itself only
		if (_event.GetTargetElement() != m_element)
			return;
		auto* source = DragSource::fromEvent(_event);
		if (!source || !canDrop(_event, source))
			return;
		m_source = source;
		update(_event);
		if (!m_keyRoot)
		{
			if (auto* ctx = m_element->GetContext())
			{
				m_keyRoot = ctx->GetRootElement();
				m_keyRoot->AddEventListener(Rml::EventId::Keydown, &m_keyListener);
				m_keyRoot->AddEventListener(Rml::EventId::Keyup, &m_keyListener);
			}
		}
	}

	void DragTarget::onDragMove(const Rml::Event& _event)
	{
		// dragmove and dragdrop go to the deepest element under the pointer and bubble: a drop on a node's
		// text reaches the node; a target that the pointer is over has m_source set
		if (m_source)
			update(_event);
	}

	void DragTarget::onDragOut(const Rml::Event& _event)
	{
		if (_event.GetTargetElement() == m_element)
			stop();
	}

	void DragTarget::onDragDrop(const Rml::Event& _event)
	{
		if (!m_source)
			return;
		auto* source = m_source;
		update(_event);
		if (canDrop(_event, source) && source->getDragData())
		{
			const auto* data = source->getDragData();
			if (const auto* files = dynamic_cast<const FileDragData*>(data); files && !files->files.empty())
				dropFiles(_event, files, files->files);
			else
				drop(_event, source, data);
		}
		stop();
	}

	void DragTarget::onKey(const Rml::Event& _event)
	{
		if (m_source)
			setShift(m_allowShift && shiftOf(_event));
	}

	void DragTarget::stop()
	{
		m_source = nullptr;
		setLocationClass({});
		setShift(false);
		m_locationH = m_locationV = Location::None;
		if (m_keyRoot)
		{
			m_keyRoot->RemoveEventListener(Rml::EventId::Keydown, &m_keyListener);
			m_keyRoot->RemoveEventListener(Rml::EventId::Keyup, &m_keyListener);
			m_keyRoot = nullptr;
		}
	}

	void DragTarget::update(const Rml::Event& _event)
	{
		setShift(m_allowShift && shiftOf(_event));

		const Rml::Vector2f mouse{_event.GetParameter<float>("mouse_x", 0.0f), _event.GetParameter<float>("mouse_y", 0.0f)};
		const auto pos = m_element->GetAbsoluteOffset(Rml::BoxArea::Padding);
		const auto size = m_element->GetBox().GetSize(Rml::BoxArea::Padding);
		const auto local = mouse - pos;

		const auto third = [](const float _v, const float _extent)
		{
			if (_v < _extent / 3.0f)
				return Location::Left;
			if (_v >= _extent * 2.0f / 3.0f)
				return Location::Right;
			return Location::Center;
		};

		const auto h = m_horizontal ? third(local.x, size.x) : Location::Center;
		const auto v = m_vertical ? third(local.y, size.y) : Location::Center;

		if (h == m_locationH && v == m_locationV)
			return;
		m_locationH = h;
		m_locationV = v;

		static constexpr const char* g_h[] = {"", "left", "", "right"};
		static constexpr const char* g_v[] = {"", "top", "center", "bottom"};
		std::string name = "dragover";
		name += g_h[static_cast<int>(h)];
		name += (h != Location::Center || v != Location::Center) ? g_v[static_cast<int>(v)] : "center";
		setLocationClass(name);
	}

	void DragTarget::setLocationClass(const std::string& _class)
	{
		if (_class == m_locationClass)
			return;
		if (!m_locationClass.empty())
			m_element->SetPseudoClass(m_locationClass, false);
		m_locationClass = _class;
		if (!m_locationClass.empty())
			m_element->SetPseudoClass(m_locationClass, true);
	}

	void DragTarget::setShift(const bool _shift)
	{
		if (_shift == m_shift)
			return;
		m_shift = _shift;
		m_element->SetPseudoClass("shift", _shift);
	}

	// ExternalFileDrag

	class ExternalFileDrag::Source final : public DragSource
	{
	public:
		Source(Rml::Element* _element, std::vector<std::string> _files) : DragSource(_element), m_files(std::move(_files)) {}
		std::unique_ptr<DragData> createDragData() override
		{
			auto data = std::make_unique<FileDragData>();
			data->files = m_files;
			return data;
		}
	private:
		std::vector<std::string> m_files;
	};

	ExternalFileDrag::ExternalFileDrag() = default;

	ExternalFileDrag::~ExternalFileDrag()
	{
		remove();
	}

	bool ExternalFileDrag::enter(Rml::ElementDocument& _document, const std::vector<std::string>& _files, const int _x, const int _y)
	{
		if (m_element || _files.empty())
			return false;
		auto* context = _document.GetContext();
		if (!context)
			return false;

		// The element covers the whole document, above everything, so the press lands on it wherever the
		// pointer is, in whatever space the host maps the pointer to. RmlUi leaves the dragged element out
		// when it looks for the element under the pointer, so the targets below see the drag.
		auto element = _document.CreateElement("div");
		element->SetProperty(Rml::PropertyId::Position, Rml::Property(Rml::Style::Position::Absolute));
		element->SetProperty(Rml::PropertyId::Left, Rml::Property(0.0f, Rml::Unit::PX));
		element->SetProperty(Rml::PropertyId::Top, Rml::Property(0.0f, Rml::Unit::PX));
		element->SetProperty(Rml::PropertyId::Width, Rml::Property(100.0f, Rml::Unit::PERCENT));
		element->SetProperty(Rml::PropertyId::Height, Rml::Property(100.0f, Rml::Unit::PERCENT));
		element->SetProperty(Rml::PropertyId::ZIndex, Rml::Property(1000, Rml::Unit::NUMBER));
		element->SetProperty(Rml::PropertyId::Drag, Rml::Property(Rml::Style::Drag::DragDrop));
		element->SetAttribute("data-pm", "external-drag");

		m_context = context;
		m_element = _document.AppendChild(std::move(element));
		m_source = std::make_unique<Source>(m_element, _files);

		// a layout for the element, then a press on it and a few moves start RmlUi's drag
		m_context->Update();
		m_context->ProcessMouseMove(_x, _y, 0);
		m_context->ProcessMouseButtonDown(0, 0);
		m_context->ProcessMouseMove(_x + 1, _y - 1, 0);
		m_context->ProcessMouseMove(_x - 1, _y + 1, 0);
		m_context->ProcessMouseMove(_x, _y, 0);
		return DragSource::current() == m_source.get();
	}

	void ExternalFileDrag::move(const int _x, const int _y)
	{
		if (m_element)
			m_context->ProcessMouseMove(_x, _y, 0);
	}

	void ExternalFileDrag::drop(const int _x, const int _y)
	{
		if (!m_element)
			return;
		m_context->ProcessMouseMove(_x, _y, 0);
		m_context->ProcessMouseButtonUp(0, 0);
		remove();
	}

	void ExternalFileDrag::exit()
	{
		if (!m_element)
			return;
		auto* context = m_context;
		remove();
		context->ProcessMouseLeave();
	}

	void ExternalFileDrag::remove()
	{
		if (!m_element)
			return;
		// the source detaches before the element goes
		m_source.reset();
		if (auto* parent = m_element->GetParentNode())
			parent->RemoveChild(m_element);
		m_element = nullptr;
		m_context = nullptr;
	}
}
