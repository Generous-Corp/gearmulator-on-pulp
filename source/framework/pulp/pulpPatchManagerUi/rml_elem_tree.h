#pragma once

// The element side of a tree: every node is a DOM clone of the first <treenode>
// child of the <tree> element; nodes of collapsed parents are detached. Mirrors
// juceRmlUi::ElemTree / juceRmlUi::ElemTreeNode. Controllers attach to the
// document's own elements as event listeners instead of being custom elements.

#include <functional>
#include <map>
#include <memory>
#include <string>

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/EventListener.h>

#include "rml_tree.h"

namespace pulpPatchManagerUi::rml
{
	class ElemTree;

	namespace helper
	{
		bool isCommandKey(const Rml::Event& _event);	// Cmd on macOS, Ctrl elsewhere
		bool isShiftKey(const Rml::Event& _event);
		bool isContextMenu(const Rml::Event& _event);	// right button down
		Rml::Vector2f getMousePos(const Rml::Event& _event);
		Rml::Input::KeyIdentifier getKeyIdentifier(const Rml::Event& _event);
		Rml::Element* findChild(Rml::Element* _parent, const std::string& _id);
	}

	class ElemTreeNode : public Rml::EventListener
	{
	public:
		ElemTreeNode() = default;
		~ElemTreeNode() override;

		ElemTreeNode(const ElemTreeNode&) = delete;
		ElemTreeNode& operator = (const ElemTreeNode&) = delete;

		void attach(ElemTree& _tree, Rml::Element* _element);
		void detach();

		Rml::Element* getElement() const { return m_element; }
		ElemTree* getTree() const { return m_tree; }

		virtual void setNode(const TreeNodePtr& _node);
		const TreeNodePtr& getNode() const { return m_node; }

		void ProcessEvent(Rml::Event& _event) override;

		virtual void onClick() {}
		virtual void onAttached() {}	// the element is known (drag source and target hook in here)
		virtual void openContextMenu(const Rml::Event&) {}

	protected:
		virtual void onSelectedChanged(bool _selected);
		virtual void onOpenedChanged(bool _opened);
		virtual void onVisibilityChanged(bool _visible);
		virtual void onChildAdded(const TreeNodePtr& _child);
		virtual void onChildRemoved(const TreeNodePtr& _child);

	private:
		void updatePropertiesFromNode();
		void updateSelectedProperties();
		void updateOpenClosedProperties();
		void updateVisibilityProperties();

		ElemTree* m_tree = nullptr;
		Rml::Element* m_element = nullptr;
		TreeNodePtr m_node;

		baseLib::EventListener<TreeNodePtr, bool> m_onSelectedChanged;
		baseLib::EventListener<TreeNodePtr, bool> m_onOpenedChanged;
		baseLib::EventListener<TreeNodePtr, bool> m_onVisibilityChanged;
		baseLib::EventListener<TreeNodePtr, TreeNodePtr> m_onChildAdded;
		baseLib::EventListener<TreeNodePtr, TreeNodePtr> m_onChildRemoved;
	};

	class ElemTree final : public TreeObserver
	{
	public:
		using ControllerFactory = std::function<std::unique_ptr<ElemTreeNode>(const TreeNodePtr&)>;

		explicit ElemTree(Rml::Element* _treeElement);
		~ElemTree() override;

		ElemTree(const ElemTree&) = delete;
		ElemTree& operator = (const ElemTree&) = delete;

		void setControllerFactory(ControllerFactory _factory) { m_factory = std::move(_factory); }

		Tree& getTree() { return m_tree; }
		Rml::Element* getElement() const { return m_element; }

		void childAdded(const TreeNodePtr& _parent, const TreeNodePtr& _child) override;
		void childRemoved(const TreeNodePtr& _parent, const TreeNodePtr& _child) override;

		void setElementVisibility(const TreeNodePtr& _node, bool _isVisible);

	private:
		struct NodeElement
		{
			std::unique_ptr<ElemTreeNode> controller;
			Rml::Element* active = nullptr;	// in the document
			Rml::ElementPtr inactive;			// detached, its parent node is closed
		};

		void updateNodeElements(const TreeNodePtr& _node);
		void createNodeElement(const TreeNodePtr& _node);
		void applyIndent(const TreeNodePtr& _node, Rml::Element& _elem) const;
		Rml::Element* insertElement(const TreeNodePtr& _node, Rml::ElementPtr&& _elem);
		void destroy(const TreeNodePtr& _node);

		Rml::Element* m_element;
		Rml::Element* m_template = nullptr;
		ControllerFactory m_factory;
		std::map<TreeNodePtr, NodeElement> m_nodes;
		Tree m_tree;	// last, so that its destructor still finds the maps above
	};
}
