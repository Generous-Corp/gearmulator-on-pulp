#include "rml_tree.h"

#include <algorithm>
#include <cassert>

namespace pulpPatchManagerUi::rml
{
	TreeNode::TreeNode(Tree& _tree) : m_tree(_tree)
	{
	}

	void TreeNode::clear()
	{
		while (!m_children.empty())
		{
			const auto child = m_children.back();
			child->clear();
			child->setParent(nullptr);
		}
	}

	bool TreeNode::setParent(const TreeNodePtr& _parent, const size_t _position)
	{
		if (m_parent.lock() == _parent)
			return true;

		if (_parent && &_parent->m_tree != &m_tree)
			return false;

		auto self = shared_from_this();

		if (auto parent = m_parent.lock())
		{
			const auto it = std::find(parent->m_children.begin(), parent->m_children.end(), self);
			assert(it != parent->m_children.end());
			const auto elem = *it;  // NOLINT(performance-unnecessary-copy-initialization)
			parent->m_children.erase(it);
			parent->evChildRemoved(parent, elem);
			m_tree.m_observer.childRemoved(parent, elem);
		}

		m_parent = _parent;

		if (_parent)
		{
			if (_position >= _parent->m_children.size())
				_parent->m_children.push_back(self);
			else
				_parent->m_children.insert(_parent->m_children.begin() + static_cast<ptrdiff_t>(_position), self);

			_parent->evChildAdded(_parent, self);
			m_tree.m_observer.childAdded(_parent, self);
		}
		else
		{
			setSelected(false);
		}

		evParentChanged(self);
		return true;
	}

	bool TreeNode::setParent(const TreeNodePtr& _parent, const SortedInsertionComparer& _comparer)
	{
		if (!_parent || getParent() == _parent)
			return setParent(_parent);

		const auto self = shared_from_this();
		const auto& children = _parent->m_children;
		const auto it = std::lower_bound(children.begin(), children.end(), self, _comparer);
		return setParent(_parent, static_cast<size_t>(std::distance(children.begin(), it)));
	}

	TreeNodePtr TreeNode::getChild(const size_t _index) const
	{
		return _index < m_children.size() ? m_children[_index] : nullptr;
	}

	bool TreeNode::addChild(const TreeNodePtr& _child, const size_t _position)
	{
		return _child->setParent(shared_from_this(), _position);
	}

	size_t TreeNode::getChildIndex(const TreeNodePtr& _child) const
	{
		const auto it = std::find(m_children.begin(), m_children.end(), _child);
		return it != m_children.end() ? static_cast<size_t>(std::distance(m_children.begin(), it)) : InvalidIndex;
	}

	TreeNodePtr TreeNode::getPreviousNode(const bool _visibleOnly)
	{
		auto parent = getParent();
		if (!parent)
			return {};
		auto sibling = getPreviousSibling();
		if (!sibling)
			return parent;
		while (!sibling->empty() && (!_visibleOnly || sibling->isOpened()))
			sibling = sibling->getChildren().back();
		return sibling;
	}

	TreeNodePtr TreeNode::getPreviousSibling()
	{
		auto parent = getParent();
		if (!parent)
			return {};
		const auto index = parent->getChildIndex(shared_from_this());
		if (index == 0 || index == InvalidIndex)
			return {};
		return parent->getChild(index - 1);
	}

	TreeNodePtr TreeNode::getNextNode(const bool _visibleOnly)
	{
		if (!empty() && (!_visibleOnly || isOpened()))
			return m_children.front();

		auto parent = getParent();
		if (!parent)
			return {};

		if (auto sibling = getNextSibling())
			return sibling;

		while (parent)
		{
			if (auto s = parent->getNextSibling())
				return s;
			parent = parent->getParent();
		}
		return {};
	}

	TreeNodePtr TreeNode::getNextSibling()
	{
		auto parent = getParent();
		if (!parent)
			return {};
		const auto index = parent->getChildIndex(shared_from_this());
		if (index == InvalidIndex || index + 1 >= parent->m_children.size())
			return {};
		return parent->getChild(index + 1);
	}

	size_t TreeNode::getDepth() const
	{
		size_t depth = 0;
		auto parent = getParent();
		while (parent)
		{
			++depth;
			parent = parent->getParent();
		}
		return depth;
	}

	bool TreeNode::setOpened(const bool _isOpened)
	{
		if (m_isOpened == _isOpened)
			return false;
		m_isOpened = _isOpened;
		evOpenedChanged(shared_from_this(), m_isOpened);
		for (auto& child : m_children)
			child->notifyVisibilityChanged();
		return true;
	}

	bool TreeNode::isVisible() const
	{
		const auto parent = getParent();
		if (!parent)
			return true;
		if (parent->isClosed())
			return false;
		return parent->isVisible();
	}

	void TreeNode::makeVisible()
	{
		auto p = getParent();
		while (p)
		{
			p->setOpened(true);
			p = p->getParent();
		}
	}

	bool TreeNode::setSelected(const bool _selected, const bool _allowMultiselect)
	{
		if (m_isSelected == _selected)
			return false;

		m_isSelected = _selected;

		auto self = shared_from_this();

		if (_selected)
		{
			if (!(_allowMultiselect && m_tree.isMultiSelectEnabled()))
			{
				const auto prev = m_tree.getSelectedNodes();
				for (const auto& node : prev)
					node->setSelected(false, false);
			}
			m_tree.addSelectedNode(self);
		}
		else
		{
			m_tree.removeSelectedNode(self);
		}

		evSelectedChanged(self, m_isSelected);
		m_tree.evNodeSelectionChanged(self, m_isSelected);
		return true;
	}

	bool TreeNode::handleNavigationKey(const Rml::Input::KeyIdentifier _key)
	{
		using namespace Rml::Input;

		switch (_key)
		{
		case KI_RIGHT:
			if (!empty() && isClosed())
			{
				setOpened(true);
				return true;
			}
			if (auto child = getChild(0))
				return child->setSelected(true);
			if (auto next = getNextSibling())
				return next->setSelected(true);
			break;
		case KI_LEFT:
			if (!empty() && isOpened())
			{
				setOpened(false);
				return true;
			}
			if (auto parent = getParent(); parent && !parent->isRoot())
				return parent->setSelected(true);
			break;
		case KI_UP:
			if (auto prev = getPreviousNode(true); prev && !prev->isRoot())
				return prev->setSelected(true);
			break;
		case KI_DOWN:
			if (auto next = getNextNode(true))
				return next->setSelected(true);
			break;
		default:
			return false;
		}
		return false;
	}

	void TreeNode::notifyVisibilityChanged()
	{
		evVisibilityChanged(shared_from_this(), isVisible());
		for (auto& child : m_children)
			child->notifyVisibilityChanged();
	}

	Tree::Tree(TreeObserver& _observer) : m_observer(_observer), m_root(std::make_shared<TreeNode>(*this))
	{
		m_root->setOpened(true);
	}

	Tree::~Tree()
	{
		m_root->clear();
		m_root.reset();
	}

	void Tree::clearSelectedNodes() const
	{
		while (!m_selectedNodes.empty())
		{
			auto n = *m_selectedNodes.begin();
			n->setSelected(false, false);
		}
	}

	bool Tree::addSelectedNode(const TreeNodePtr& _node)
	{
		return m_selectedNodes.insert(_node).second;
	}

	bool Tree::removeSelectedNode(const TreeNodePtr& _node)
	{
		return m_selectedNodes.erase(_node) != 0;
	}
}
