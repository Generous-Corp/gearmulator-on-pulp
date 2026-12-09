#pragma once

// The canvas frame record of juceRmlUi/rmlCanvasFrame.h without framework types. The other frontend reuses the last
// presentation of a Metal panel whose only change is a blinking canvas; this frontend never enables it
// (RmlComponent::getMetalCanvasFrame() is null), so the record only has to compile for the renderer proxy and the
// canvas element that consult it.

#include "RmlUi/Core/Vector2.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

namespace juceRmlUi
{
	struct CanvasFrame
	{
		struct Bounds
		{
			int x = 0, y = 0, width = 0, height = 0;
			bool operator==(const Bounds& _other) const
			{
				return x == _other.x && y == _other.y && width == _other.width && height == _other.height;
			}
			bool operator!=(const Bounds& _other) const { return !(*this == _other); }
		};

		enum Op : uintptr_t { Geometry, ScissorEnabled, Scissor, ClipEnabled, Clip, NoTransform };
		using Command = std::array<uintptr_t, 6>;
		std::vector<Command> commands, previous;
		Rml::Vector2<int> viewport{};
		Bounds bounds, previousBounds;
		std::map<uintptr_t, std::shared_ptr<void>> images;
		uintptr_t texture = 0, presented = 0, capture = 0;
		bool insideCanvas = false;
		bool eligible = true;

		void setBounds(const float _x, const float _y, const float _width, const float _height)
		{
			const auto left = static_cast<int>(std::floor(_x)) - 1;
			const auto top = static_cast<int>(std::floor(_y)) - 1;
			const auto right = static_cast<int>(std::ceil(_x + _width)) + 1;
			const auto bottom = static_cast<int>(std::ceil(_y + _height)) + 1;
			bounds = {left, top, right - left, bottom - top};
		}

		static uintptr_t floatBits(float value)
		{
			uint32_t bits;
			std::memcpy(&bits, &value, sizeof(bits));
			return bits;
		}

		void begin()
		{
			commands.clear();
			texture = 0;
			bounds = {};
			eligible = true;
		}

		void invalidate()
		{
			previous.clear();
			images.clear();
			presented = capture = 0;
		}
	};
}
