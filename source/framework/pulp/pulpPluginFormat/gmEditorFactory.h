#pragma once

#include <chrono>

// The editor of a product's Pulp-lane plug-in: the product's own editor (its skin, in the Pulp editor window over
// the native surface) behind Pulp's editor-host contract, so the format adapters open it as they open any
// contract editor (AU v2: the Cocoa view factory serves it through kAudioUnitProperty_CocoaUI).
//
// pulp_add_plugin(... UI gmPulpEditorUi) makes this the plug-in's editor factory. The processor must be a
// GmFormatProcessor over a jucePluginEditorLib::Processor; for any other the factory builds no editor.
//
// GM_PULP_TRACE_INSTANCES=1 prints one stderr line per editor construction, attach, size, detach and destruction,
// with the number of editors alive, so a host-side probe can tell from outside that the editor opened its
// document, followed a resize and closed.

namespace pulp::format
{
	class EditorFactory;
}

namespace pulpPluginLib
{
	pulp::format::EditorFactory* gmEditorFactory();

	// Preset step keys: with this on, a plain Up or [ steps to the previous preset and a plain Down or ] to the next
	// (as the editor's previous and next buttons do) while the user has clicked into the editor and nothing in it holds
	// focus; every other key, and any key with a modifier, stays with the host. Off by default; a product that wants the
	// keys turns it on for its image before an editor is made.
	void gmEditorPresetStepKeys(bool _on);

	// editors alive in this image, for tests
	int gmLiveEditors();

	// Whether an editor asks its host back for the nearest size on the skin's aspect when the host set an off-aspect
	// size without negotiating it (once the host's sizes have settled). A bundle's VST3 and CLAP entries turn it on;
	// AU v2 leaves it off, so a host's frame drag crops the editor there as it does the original's.
	void gmEditorAskBackOffAspectHostSizes(bool _on);

	// Tests: the clock the ask-back's settle time is measured on (null restores the steady clock), so a test drives
	// the host's pauses exactly instead of depending on the machine's load.
	void gmEditorAskBackClockForTest(std::chrono::steady_clock::time_point (*_now)());
}
