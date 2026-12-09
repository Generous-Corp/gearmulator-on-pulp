#pragma once

#include "pluginEditorState.h"

namespace juceRmlUi
{
	class RmlComponent;
}

namespace jucePluginEditorLib
{
	class Config;

	// The editor window's size and scale, without the window: what each frontend's window shows the skin at, which
	// sizes it accepts, and the GUI scale it keeps in the config. pluginEditorWindow.cpp (JUCE) and the Pulp
	// frontend's window both apply it, so a skin opens and resizes at the same sizes in either.
	//
	// The fixed window mode scales the skin with the window and keeps its aspect ratio; the free window mode (a skin
	// whose body sets it) gives the skin more or less room at a zoom, within the body's min and max sizes.
	class EditorWindowLayout
	{
	public:
		struct Limits
		{
			int minWidth = 0;
			int minHeight = 0;
			int maxWidth = 0;
			int maxHeight = 0;
			double aspectRatio = 0.0;	// width / height, 0 for none
		};

		EditorWindowLayout(PluginEditorState& _state, Config& _config);

		bool hasSkinSize() const { return m_state.getWidth() && m_state.getHeight(); }
		bool isFreeWindowMode() const;
		juceRmlUi::RmlComponent* getRmlComponent() const;

		// What the window does for a new scale or a new skin: take size, then, if the scale is set, store it with
		// saveGuiScale() once the window has its new size (the size change itself stores the scale it produces,
		// and the scale chosen has to win)
		struct Change
		{
			WindowSize size;
			float scaleToSave = 0.0f;	// percent, 0: nothing to store
		};

		// The skin arrived (or changed): the window size for the GUI scale in the config, its limits updated. In the
		// fixed window mode the scale is stored again
		Change initFromConfig(const WindowSize& _current);

		// a new GUI scale in percent
		Change setGuiScale(float _percent, const WindowSize& _current);

		void saveGuiScale(float _percent) const;

		// The window has the size _size, from the user or the host. False if the editor did not take it; true if it
		// did, and the scale or the free window size were kept
		// _fitted: the size is the opening fit to a small screen. It is taken without storing the scale or the free
		// window size it produces, and the scale and size the user last chose stay what is saved until the user or
		// the host gives a size of their own
		bool resized(const WindowSize& _size, bool _fitted = false);

		// the skin changed its own size or limits: the size the window takes
		WindowSize onSkinSizeChanged(const WindowSize& _current);

		// the free window size a state restored, within the limits
		WindowSize getRestoredFreeWindowSize() const;

		const Limits& getLimits() const { return m_limits; }
		WindowSize constrain(const WindowSize& _size) const;
		bool isMinimumSize(const WindowSize& _size) const;

		// editor pixels per skin pixel (GUI scale in percent times the skin's root scale, over 100)
		float getSkinScale() const { return m_skinScale; }

	private:
		void updateLimits();
		WindowSize getSizeForScale(float _percent) const;
		WindowSize getSizeForSkinScale(float _scale) const;

		PluginEditorState& m_state;
		Config& m_config;
		Limits m_limits;
		// In the free window mode it is the zoom and does not depend on the window size.
		float m_skinScale = 0.0f;
		bool m_fitActive = false;	// the window is at a size fitted to the screen: its scale is not the user's, so not stored
	};
}
