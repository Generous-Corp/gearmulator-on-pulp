#pragma once

// Tree model behind a <tree> element: nodes, open/closed, selection, keyboard
// navigation. Mirrors juceRmlUi::Tree / juceRmlUi::TreeNode.

#include <functional>
#include <limits>
#include <memory>
#include <set>
#include <vector>

#include "baseLib/event.h"

#include <RmlUi/Core/Input.h>

namespace pulpPatchManagerUi::rml
{
	// Counts the changes this module makes to the document (UI thread). A host that paints only when asked
	// compares it before and after a tick to know that a frame is needed.
	inline uint64_t& domChanges()
	{
		static uint64_t counter = 0;
		return counter;
	}
	inline void touchDom() { ++domChanges(); }

	class ElemTreeNode;
	class Tree;
	class TreeNode;
	using TreeNodePtr = std::shared_ptr<TreeNode>;

	// what the element side of a tree needs to hear about
	class TreeObserver
	{
	public:
		virtual ~TreeObserver() = default;
		virtual void childAdded(const TreeNodePtr& _parent, const TreeNodePtr& _child) = 0;
		virtual void childRemoved(const TreeNodePtr& _parent, const TreeNodePtr& _child) = 0;
	};

	class TreeNode : public std::enable_shared_from_this<TreeNode>
	{
	public:
		using Children = std::vector<TreeNodePtr>;
		using SortedInsertionComparer = std::function<bool(const TreeNodePtr&, const TreeNodePtr&)>;
		static constexpr size_t InvalidIndex = std::numeric_limits<size_t>::max();

		baseLib::Event<TreeNodePtr> evParentChanged;
		baseLib::Event<TreeNodePtr, TreeNodePtr> evChildAdded;
		baseLib::Event<TreeNodePtr, TreeNodePtr> evChildRemoved;
		baseLib::Event<TreeNodePtr, bool> evOpenedChanged;
		baseLib::Event<TreeNodePtr, bool> evSelectedChanged;
		baseLib::Event<TreeNodePtr, bool> evVisibilityChanged;

		explicit TreeNode(Tree& _tree);
		virtual ~TreeNode() = default;

		bool isRoot() const { return m_parent.expired(); }
		bool empty() const { return m_children.empty(); }
		size_t size() const { return m_children.size(); }
		void clear();

		TreeNodePtr getParent() const { return m_parent.lock(); }
		bool setParent(const TreeNodePtr& _parent, size_t _position = InvalidIndex);
		bool setParent(const TreeNodePtr& _parent, const SortedInsertionComparer& _comparer);
		void removeFromParent() { setParent(nullptr); }

		const Children& getChildren() const { return m_children; }
		TreeNodePtr getChild(size_t _index) const;
		bool addChild(const TreeNodePtr& _child, size_t _position = InvalidIndex);
		size_t getChildIndex(const TreeNodePtr& _child) const;

		TreeNodePtr getPreviousNode(bool _visibleOnly);
		TreeNodePtr getPreviousSibling();
		TreeNodePtr getNextNode(bool _visibleOnly);
		TreeNodePtr getNextSibling();

		size_t getDepth() const;

		bool isOpened() const { return m_isOpened; }
		bool isClosed() const { return !m_isOpened; }
		bool setOpened(bool _isOpened);
		bool isVisible() const;	// all nodes on the path to the root are opened
		void makeVisible();

		bool isSelected() const { return m_isSelected; }
		bool setSelected(bool _selected, bool _allowMultiselect = false);

		bool handleNavigationKey(Rml::Input::KeyIdentifier _key);

		Tree& getTree() const { return m_tree; }

		void setElement(ElemTreeNode* _element) { m_element = _element; }
		ElemTreeNode* getElement() const { return m_element; }

	private:
		void notifyVisibilityChanged();

		Tree& m_tree;
		std::weak_ptr<TreeNode> m_parent;
		Children m_children;
		bool m_isOpened = false;
		bool m_isSelected = false;
		ElemTreeNode* m_element = nullptr;
	};

	class Tree
	{
	public:
		friend class TreeNode;

		baseLib::Event<TreeNodePtr, bool> evNodeSelectionChanged;

		explicit Tree(TreeObserver& _observer);
		~Tree();

		TreeNodePtr& getRoot() { return m_root; }
		bool empty() const { return m_root->empty(); }
		void clear() { m_root->clear(); }

		const auto& getSelectedNodes() const { return m_selectedNodes; }
		void clearSelectedNodes() const;

		void setEnableMultiSelect(const bool _multiselect) { m_enableMultiselect = _multiselect; }
		bool isMultiSelectEnabled() const { return m_enableMultiselect; }

		void setAllowDeselectOnSecondClick(const bool _allow) { m_allowDeselectOnSecondClick = _allow; }
		bool getAllowDeselectOnSecondClick() const { return m_allowDeselectOnSecondClick; }

	private:
		bool addSelectedNode(const TreeNodePtr& _node);
		bool removeSelectedNode(const TreeNodePtr& _node);

		TreeObserver& m_observer;
		TreeNodePtr m_root;
		std::set<TreeNodePtr> m_selectedNodes;
		bool m_allowDeselectOnSecondClick = false;
		bool m_enableMultiselect = false;
	};
}
