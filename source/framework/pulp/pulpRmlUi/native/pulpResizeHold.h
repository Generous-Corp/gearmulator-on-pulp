#pragma once

// Whether the frame of a skin that just changed its own size is held back. In the fixed window mode the document is
// drawn scaled to the view's width, so a document that grew or shrank is cut off, or leaves an empty band, until the
// host gives the view the matching size. That happens on the main thread, a frame or more after the layout changed.
// From the size change on, frames are held while the view's aspect differs from the document's, so the first frame
// presented after the change is already at the new size. A host that refuses the size cannot freeze the editor: the
// hold ends after a time bound. Pure, for its test.

#include <cmath>

namespace juceRmlUi
{
	struct ResizeHold
	{
		static constexpr double MaxSeconds = 0.5;	// a host that has not resized by then gets the frame anyway
		static constexpr double TolerancePixels = 2.0;	// rounding of the document and render sizes

		// the render size (pixels) does not have the document's aspect: drawn now, the document would not fit
		static bool mismatch(const int _docWidth, const int _docHeight, const int _renderWidth, const int _renderHeight)
		{
			if (_docWidth <= 0 || _docHeight <= 0 || _renderWidth <= 0 || _renderHeight <= 0)
				return false;
			const double expectedHeight = static_cast<double>(_renderWidth) * _docHeight / _docWidth;
			return std::abs(expectedHeight - _renderHeight) > TolerancePixels;
		}

		// the document changed its size at _now (seconds), in the fixed window mode
		void documentResized(const double _now)
		{
			m_since = _now;
		}

		// true while the frame is held: since a document size change, for as long as the sizes do not match and the
		// time bound has not passed
		bool held(const bool _mismatch, const double _now)
		{
			if (m_since < 0.0)
				return false;
			if (!_mismatch || _now - m_since >= MaxSeconds)
			{
				m_since = -1.0;
				return false;
			}
			return true;
		}

		bool active() const { return m_since >= 0.0; }

	private:
		double m_since = -1.0;
	};

	// When the host hears of a skin's own size change. The first frame of a page shown for the first time creates its
	// textures (decodes, resamples, uploads), which can take several frame times. Asked for its size at once, the host
	// resizes the view and the old frame stays in it, with an empty band, until that frame is ready. So the new layout is
	// first drawn where nobody sees it, and the host is asked once that draw is done: the resize and the new content
	// arrive together. The bound applies until the unseen frame is handed to the renderer (no renderer, no frame
	// submitted); once it is, the next update runs after the draw, and the host is told then. Pure, for its test.
	struct SizeChangePost
	{
		static constexpr double MaxSeconds = 0.15;	// the longest the host waits for an unseen draw that has not started

		// a size change to tell the host about, at _now (seconds)
		void begin(const double _now) { m_since = _now; }

		bool pending() const { return m_since >= 0.0; }

		// true once: when the host is to be told, the unseen draw being done (_warmDone) or the bound passed
		bool due(const bool _warmDone, const double _now)
		{
			if (m_since < 0.0)
				return false;
			if (!_warmDone && _now - m_since < MaxSeconds)
				return false;
			m_since = -1.0;
			return true;
		}

	private:
		double m_since = -1.0;
	};
}
