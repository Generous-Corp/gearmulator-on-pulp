#include "rml_elem_tree.h"

#include <RmlUi/Core/Box.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/ScrollTypes.h>

namespace pulpPatchManagerUi::rml
{
	namespace helper
	{
		bool isCommandKey(const Rml::Event& _event)
		{
#ifdef __APPLE__
			return _event.GetParameter<bool>("meta_key", false);
#else
			return _event.GetParameter<bool>("ctrl_key", false);
#endif
		}

		bool isShiftKey(const Rml::Event& _event)
		{
			return _event.GetParameter<bool>("shift_key", false);
		}

		bool isContextMenu(const Rml::Event& _event)
		{
			return _event.GetId() == Rml::EventId::Mousedown && _event.GetParameter<int>("button", 0) == 1;
		}

		Rml::Vector2f getMousePos(const Rml::Event& _event)
		{
			return {_event.GetParameter<float>("mouse_x", 0.0f), _event.GetParameter<float>("mouse_y", 0.0f)};
		}

		Rml::Input::KeyIdentifier getKeyIdentifier(const Rml::Event& _event)
		{
			return static_cast<Rml::Input::KeyIdentifier>(_event.GetParameter<int>("key_identifier", Rml::Input::KI_UNKNOWN));
		}

		Rml::Element* findChild(Rml::Element* _parent, const std::string& _id)
		{
			if (!_parent)
				return nullptr;
			for (int i = 0; i < _parent->GetNumChildren(); ++i)
			{
				auto* c = _parent->GetChild(i);
				if (c->GetId() == _id)
					return c;
				if (auto* r = findChild(c, _id))
					return r;
			}
			return nullptr;
		}
	}

	// ---------------------------------------------------------------- ElemTreeNode

	ElemTreeNode::~ElemTreeNode()
	{
		detach();
		if (m_node && m_node->getElement() == this)
			m_node->setElement(nullptr);
	}

	void ElemTreeNode::attach(ElemTree& _tree, Rml::Element* _element)
	{
		m_tree = &_tree;
		m_element = _element;
		m_element->AddEventListener(Rml::EventId::Click, this);
		m_element->AddEventListener(Rml::EventId::Keydown, this);
		m_element->AddEventListener(Rml::EventId::Mousedown, this);
		onAttached();
	}

	void ElemTreeNode::detach()
	{
		if (!m_element)
			return;
		m_element->RemoveEventListener(Rml::EventId::Click, this);
		m_element->RemoveEventListener(Rml::EventId::Keydown, this);
		m_element->RemoveEventListener(Rml::EventId::Mousedown, this);
		m_element = nullptr;
	}

	void ElemTreeNode::setNode(const TreeNodePtr& _node)
	{
		if (m_node == _node)
			return;

		m_node = _node;

		if (!m_node)
		{
			m_onChildAdded.reset();
			m_onChildRemoved.reset();
			m_onSelectedChanged.reset();
			m_onOpenedChanged.reset();
			m_onVisibilityChanged.reset();
			return;
		}

		m_node->setElement(this);

		m_onChildAdded.set(m_node->evChildAdded, [this](const TreeNodePtr&, const TreeNodePtr& _child) { onChildAdded(_child); });
		m_onChildRemoved.set(m_node->evChildRemoved, [this](const TreeNodePtr&, const TreeNodePtr& _child) { onChildRemoved(_child); });
		m_onSelectedChanged.set(m_node->evSelectedChanged, [this](const TreeNodePtr&, const bool _selected) { onSelectedChanged(_selected); });
		m_onOpenedChanged.set(m_node->evOpenedChanged, [this](const TreeNodePtr&, const bool _opened) { onOpenedChanged(_opened); });
		m_onVisibilityChanged.set(m_node->evVisibilityChanged, [this](const TreeNodePtr&, const bool _visible) { onVisibilityChanged(_visible); });

		updatePropertiesFromNode();
	}

	void ElemTreeNode::ProcessEvent(Rml::Event& _event)
	{
		if (!m_node || !m_element)
			return;

		// a click on a child of a nested node reaches this node too, only handle our own
		if (_event.GetCurrentElement() != m_element)
			return;

		switch (_event.GetId())
		{
		case Rml::EventId::Click:
			{
				// a click left of the content toggles opened/closed, a click on the content selects
				if (!m_node->empty())
				{
					const auto mousePos = helper::getMousePos(_event);
					const auto x = m_element->GetAbsoluteLeft();
					const auto edgeLeftContent = m_element->GetBox().GetCumulativeEdge(Rml::BoxArea::Content, Rml::BoxEdge::Left);
					if (mousePos.x - x < edgeLeftContent)
					{
						m_node->setOpened(!m_node->isOpened());
						return;
					}
				}

				const auto allowMultiselect = helper::isCommandKey(_event);

				if (m_tree->getTree().getAllowDeselectOnSecondClick())
					m_node->setSelected(!m_node->isSelected(), allowMultiselect);
				else if (!m_node->isSelected())
					m_node->setSelected(true, allowMultiselect);

				onClick();
			}
			break;
		case Rml::EventId::Keydown:
			if (m_node->isSelected() && m_node->handleNavigationKey(helper::getKeyIdentifier(_event)))
				_event.StopPropagation();
			break;
		case Rml::EventId::Mousedown:
			if (helper::isContextMenu(_event))
			{
				if (!m_node->isSelected())
					m_node->setSelected(true, false);
				openContextMenu(_event);
				_event.StopPropagation();
			}
			break;
		default:
			break;
		}
	}

	void ElemTreeNode::onSelectedChanged(bool) { updateSelectedProperties(); }
	void ElemTreeNode::onOpenedChanged(bool) { updateOpenClosedProperties(); }
	void ElemTreeNode::onVisibilityChanged(bool) { updateVisibilityProperties(); }
	void ElemTreeNode::onChildAdded(const TreeNodePtr&) { updateOpenClosedProperties(); }
	void ElemTreeNode::onChildRemoved(const TreeNodePtr&) { updateOpenClosedProperties(); }

	void ElemTreeNode::updatePropertiesFromNode()
	{
		updateVisibilityProperties();
		updateOpenClosedProperties();
		updateSelectedProperties();
	}

	void ElemTreeNode::updateSelectedProperties()
	{
		if (!m_element)
			return;
		touchDom();
		m_element->SetPseudoClass("selected", m_node->isSelected());
		if (m_node->isSelected())
		{
			if (m_element->IsVisible(true))
				m_element->Focus();
			Rml::ScrollIntoViewOptions options;
			options.vertical = Rml::ScrollAlignment::Nearest;
			options.behavior = Rml::ScrollBehavior::Smooth;
			options.parentage = Rml::ScrollParentage::Closest;
			m_element->ScrollIntoView(options);
		}
	}

	void ElemTreeNode::updateOpenClosedProperties()
	{
		if (!m_element)
			return;
		touchDom();
		m_element->SetPseudoClass("opened", m_node->isOpened() && !m_node->empty());
		m_element->SetPseudoClass("closed", m_node->isClosed() && !m_node->empty());
		m_element->SetPseudoClass("empty", m_node->empty());
	}

	void ElemTreeNode::updateVisibilityProperties()
	{
		if (m_tree)
			m_tree->setElementVisibility(m_node, m_node->isVisible());
	}

	// ---------------------------------------------------------------- ElemTree

	ElemTree::ElemTree(Rml::Element* _treeElement) : m_element(_treeElement), m_tree(*this)
	{
		for (int i = 0; m_element && i < m_element->GetNumChildren(); ++i)
		{
			auto* c = m_element->GetChild(i);
			if (c->GetTagName() == "treenode")
			{
				m_template = c;
				break;
			}
		}
		if (m_template)
		{
			m_template->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::None));
			m_template->SetAttribute("data-pm", "template");
		}
		if (m_element)
			m_element->SetAttribute("data-pm", "1");
	}

	ElemTree::~ElemTree()
	{
		m_tree.getRoot()->clear();
		for (auto& [node, ne] : m_nodes)
			ne.controller.reset();
		m_nodes.clear();
	}

	void ElemTree::childAdded(const TreeNodePtr&, const TreeNodePtr& _child)
	{
		updateNodeElements(_child);
	}

	void ElemTree::childRemoved(const TreeNodePtr& _parent, const TreeNodePtr& _child)
	{
		for (const auto& grandchild : _child->getChildren())
			childRemoved(_child, grandchild);
		destroy(_child);
	}

	void ElemTree::destroy(const TreeNodePtr& _node)
	{
		const auto it = m_nodes.find(_node);
		if (it == m_nodes.end())
			return;

		auto ne = std::move(it->second);
		m_nodes.erase(it);

		// the controller goes first, while the element it listens to still exists
		ne.controller.reset();

		if (ne.active)
		{
			if (auto* parent = ne.active->GetParentNode())
				parent->RemoveChild(ne.active);
		}
		ne.inactive.reset();
		touchDom();
	}

	void ElemTree::setElementVisibility(const TreeNodePtr& _node, const bool _isVisible)
	{
		const auto it = m_nodes.find(_node);
		if (it == m_nodes.end())
			return;

		auto& ne = it->second;

		if (_isVisible != (ne.active != nullptr))
			touchDom();

		if (_isVisible && ne.inactive)
		{
			ne.active = insertElement(_node, std::move(ne.inactive));
		}
		else if (!_isVisible && ne.active)
		{
			if (auto* parent = ne.active->GetParentNode())
				ne.inactive = parent->RemoveChild(ne.active);
			ne.active = nullptr;
		}
	}

	void ElemTree::updateNodeElements(const TreeNodePtr& _node)
	{
		if (_node->getParent() && m_nodes.find(_node) == m_nodes.end())
			createNodeElement(_node);

		for (const auto& child : _node->getChildren())
			updateNodeElements(child);
	}

	void ElemTree::createNodeElement(const TreeNodePtr& _node)
	{
		if (!m_template || !m_element)
			return;

		auto elem = m_template->Clone();
		elem->RemoveProperty(Rml::PropertyId::Display);
		elem->SetAttribute("data-pm", "1");
		applyIndent(_node, *elem);
		elem->SetPseudoClass("depth" + std::to_string(_node->getDepth()), true);

		auto& ne = m_nodes[_node];

		if (!_node->getParent() || _node->isVisible())
			ne.active = insertElement(_node, std::move(elem));
		else
			ne.inactive = std::move(elem);

		Rml::Element* raw = ne.active ? ne.active : ne.inactive.get();

		if (m_factory)
			ne.controller = m_factory(_node);
		if (!ne.controller)
			ne.controller = std::make_unique<ElemTreeNode>();

		ne.controller->attach(*this, raw);
		ne.controller->setNode(_node);
		touchDom();
	}

	void ElemTree::applyIndent(const TreeNodePtr& _node, Rml::Element& _elem) const
	{
		const auto depth = _node->getDepth();
		const auto indent = [&](const char* _source, const Rml::PropertyId _target)
		{
			const auto* prop = m_element->GetProperty(_source);
			if (!prop)
				return;
			auto p = *prop;
			const auto base = p.Get<float>();
			if (base <= 0.0f)
				return;
			p.value = base * static_cast<float>(depth > 0 ? depth - 1 : 0);
			_elem.SetProperty(_target, p);
		};
		indent("indent-margin-left", Rml::PropertyId::MarginLeft);
		indent("indent-padding-left", Rml::PropertyId::PaddingLeft);
	}

	Rml::Element* ElemTree::insertElement(const TreeNodePtr& _node, Rml::ElementPtr&& _elem)
	{
		// insert before the next node in tree order that is in the document, so that the document order
		// always follows the tree order
		auto next = _node->getNextNode(false);
		while (next)
		{
			const auto it = m_nodes.find(next);
			if (it != m_nodes.end() && it->second.active && it->second.active->GetParentNode() == m_element)
				return m_element->InsertBefore(std::move(_elem), it->second.active);
			next = next->getNextNode(false);
		}
		return m_element->AppendChild(std::move(_elem));
	}
}
