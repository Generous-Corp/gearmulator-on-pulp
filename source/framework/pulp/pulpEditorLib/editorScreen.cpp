#include "editorScreen.h"

#include <algorithm>
#include <cmath>

namespace jucePluginEditorLib::screen
{
	bool netWorkAreaRect(const long* _data, const size_t _count, const long _desktop, Rect& _out)
	{
		if (!_data || _count < 4)
			return false;
		const size_t desktops = _count / 4;
		const size_t d = _desktop >= 0 && static_cast<size_t>(_desktop) < desktops ? static_cast<size_t>(_desktop) : 0;
		const long* v = _data + d * 4;
		if (v[2] <= 0 || v[3] <= 0)
			return false;
		_out = {static_cast<int>(v[0]), static_cast<int>(v[1]), static_cast<int>(v[2]), static_cast<int>(v[3])};
		return true;
	}

	Rect intersect(const Rect& _a, const Rect& _b)
	{
		const int x0 = std::max(_a.x, _b.x);
		const int y0 = std::max(_a.y, _b.y);
		const int x1 = std::min(_a.x + _a.w, _b.x + _b.w);
		const int y1 = std::min(_a.y + _a.h, _b.y + _b.h);
		if (x1 <= x0 || y1 <= y0)
			return {x0, y0, 0, 0};
		return {x0, y0, x1 - x0, y1 - y0};
	}

	int pickMonitor(const Rect* _monitors, const size_t _count, const int _px, const int _py)
	{
		if (!_monitors || _count == 0)
			return -1;
		for (size_t i = 0; i < _count; ++i)
		{
			const Rect& m = _monitors[i];
			if (_px >= m.x && _px < m.x + m.w && _py >= m.y && _py < m.y + m.h)
				return static_cast<int>(i);
		}
		return 0;
	}

	Area workAreaOnMonitor(const Rect* _monitors, const size_t _count, const int _px, const int _py, const Rect* _workArea)
	{
		const int i = pickMonitor(_monitors, _count, _px, _py);
		if (i < 0)
			return _workArea ? Area{_workArea->w, _workArea->h} : Area{};
		Rect r = _monitors[i];
		if (_workArea)
		{
			const Rect o = intersect(r, *_workArea);
			// a work area that misses the monitor says nothing about it
			if (o.w > 0 && o.h > 0)
				r = o;
		}
		return {r.w, r.h};
	}

	Area toPoints(const int _widthPx, const int _heightPx, const int _dpi)
	{
		if (_dpi <= 0 || _dpi == 96)
			return {_widthPx, _heightPx};
		const double k = 96.0 / _dpi;
		return {static_cast<int>(std::floor(_widthPx * k)), static_cast<int>(std::floor(_heightPx * k))};
	}
}
