#pragma once

// When a frame presented at another drawable size than the one rendered is owed again. A hidden or occluded editor
// renders only owed frames, so a frame presented with the drawable size from before a resize (a resize the layer had
// not taken yet) would otherwise stay up until the next change. The policy keeps owing frames until the presented
// size matches, for as long as the mismatch lasts up to a time bound, so a layer that never takes the size cannot
// keep a hidden editor rendering forever. Pure, for its test.

namespace juceRmlUi
{
	struct PresentRetry
	{
		static constexpr double MaxSeconds = 1.0;	// a resize the layer takes later than this is given up on

		// _stale: the last presented frame's size differs from the render size; _now in seconds. True while a frame
		// is owed for it.
		bool owed(const bool _stale, const double _now)
		{
			if (!_stale)
			{
				m_staleSince = -1.0;
				return false;
			}
			if (m_staleSince < 0.0)
				m_staleSince = _now;
			return _now - m_staleSince < MaxSeconds;
		}

	private:
		double m_staleSince = -1.0;
	};
}
