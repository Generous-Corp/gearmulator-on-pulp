#pragma once

// Decides whether a frame RmlUi just rendered differs from the one on screen.
//
// RmlUi renders the whole document on every Context::Render(); whether anything changed since the last frame is
// not reported. The tracker sits between the context and the renderer proxy, forwards what it is given, and
// records the draw commands of a frame instead of passing them on at once: if the sequence of draws (geometry,
// position, texture, scissor, clip, transform, layer composition) equals the one of the frame last presented and
// no resource was created, updated or released meanwhile, the frame would look the same, and its commands are
// dropped. Only a frame that differs is passed on, in order, for the renderer to draw and present.
//
// A call that returns a handle (a compiled geometry, a texture, a layer, a filter, a shader) or changes a
// resource cannot wait: it is passed on at once, after the draws recorded so far, and the rest of that frame goes
// through directly. Such a frame always counts as changed.
//
// Main thread only, under the RmlUi access lock: the same thread and lock that call into the context.

#include "RmlUi/Core/RenderInterface.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <type_traits>
#include <utility>
#include <vector>

namespace juceRmlUi
{
	class FrameChangeTracker final : public Rml::RenderInterface
	{
	public:
		FrameChangeTracker(Rml::CoreInstance& _core, Rml::RenderInterface& _target) : Rml::RenderInterface(_core), m_target(_target) {}

		// Before Context::Render().
		void beginFrame()
		{
			m_pending.clear();
			m_hash = Seed;
			m_passthrough = false;
			m_inFrame = true;
		}

		// After Context::Render(). True: the frame is to be presented, and its commands have been passed on. False:
		// it looks like the one on screen, nothing was passed on. _force presents it regardless (a new drawable, a
		// size or scale that moved, a screenshot).
		bool endFrame(const bool _force)
		{
			m_inFrame = false;
			const bool same = !_force && m_haveShown && (m_blindToDraws || (!m_passthrough && !m_resourcesTouched && m_hash == m_shownHash));
			m_lastVerdictSame = same;
			if (same && !m_keepAll)
			{
				m_pending.clear();
				return false;
			}
			flush();
			// a frame passed through live has no hash to compare with
			m_haveShown = !m_passthrough;
			m_shownHash = m_hash;
			m_resourcesTouched = false;
			return true;
		}

		// Tests: every frame is passed on, as if each had changed; verdictSame() still says what the tracker decided.
		void setKeepAll(const bool _on) { m_keepAll = _on; }
		bool verdictSame() const { return m_lastVerdictSame; }
		// Tests: a tracker that never sees a change, to show that the verification sees a tracker that misses changes.
		void setBlindToDraws(const bool _on) { m_blindToDraws = _on; }

		// What is on screen is no longer known (a new renderer, a drawable that was lost): the next frame is presented.
		void forgetShown() { m_haveShown = false; }

		// ---- Rml::RenderInterface: draws are recorded

		void RenderGeometry(const Rml::CompiledGeometryHandle _geometry, const Rml::Vector2f _translation, const Rml::TextureHandle _texture) override
		{
			mix(1, _geometry, _translation, _texture);
			record([this, _geometry, _translation, _texture] { m_target.RenderGeometry(_geometry, _translation, _texture); });
		}

		void EnableScissorRegion(const bool _enable) override
		{
			mix(2, _enable);
			record([this, _enable] { m_target.EnableScissorRegion(_enable); });
		}

		void SetScissorRegion(const Rml::Rectanglei _region) override
		{
			mix(3, _region);
			record([this, _region] { m_target.SetScissorRegion(_region); });
		}

		void EnableClipMask(const bool _enable) override
		{
			mix(4, _enable);
			record([this, _enable] { m_target.EnableClipMask(_enable); });
		}

		void RenderToClipMask(const Rml::ClipMaskOperation _operation, const Rml::CompiledGeometryHandle _geometry, const Rml::Vector2f _translation) override
		{
			mix(5, static_cast<int>(_operation), _geometry, _translation);
			record([this, _operation, _geometry, _translation] { m_target.RenderToClipMask(_operation, _geometry, _translation); });
		}

		void SetTransform(const Rml::Matrix4f* const _transform) override
		{
			if (_transform)
			{
				mix(6, true);
				mixBytes(_transform->data(), 16 * sizeof(float));
				const Rml::Matrix4f copy = *_transform;
				record([this, copy] { m_target.SetTransform(&copy); });
			}
			else
			{
				mix(6, false);
				record([this] { m_target.SetTransform(nullptr); });
			}
		}

		void CompositeLayers(const Rml::LayerHandle _source, const Rml::LayerHandle _destination, const Rml::BlendMode _blendMode, const Rml::Span<const Rml::CompiledFilterHandle> _filters) override
		{
			mix(7, _source, _destination, static_cast<int>(_blendMode));
			for (const auto f : _filters)
				mix(8, f);
			std::vector<Rml::CompiledFilterHandle> filters(_filters.begin(), _filters.end());
			record([this, _source, _destination, _blendMode, filters = std::move(filters)]
			{
				m_target.CompositeLayers(_source, _destination, _blendMode, Rml::Span<const Rml::CompiledFilterHandle>(filters.data(), filters.size()));
			});
		}

		void PopLayer() override
		{
			mix(9, 0);
			record([this] { m_target.PopLayer(); });
		}

		void RenderShader(const Rml::CompiledShaderHandle _shader, const Rml::CompiledGeometryHandle _geometry, const Rml::Vector2f _translation, const Rml::TextureHandle _texture) override
		{
			mix(10, _shader, _geometry, _translation, _texture);
			record([this, _shader, _geometry, _translation, _texture] { m_target.RenderShader(_shader, _geometry, _translation, _texture); });
		}

		// ---- Rml::RenderInterface: resources and handles go through at once

		Rml::CompiledGeometryHandle CompileGeometry(const Rml::Span<const Rml::Vertex> _vertices, const Rml::Span<const int> _indices) override
		{
			touch();
			return m_target.CompileGeometry(_vertices, _indices);
		}

		void ReleaseGeometry(const Rml::CompiledGeometryHandle _geometry) override
		{
			touch();
			m_target.ReleaseGeometry(_geometry);
		}

		Rml::TextureHandle LoadTexture(Rml::Vector2i& _textureDimensions, const Rml::String& _source) override
		{
			touch();
			return m_target.LoadTexture(_textureDimensions, _source);
		}

		Rml::TextureHandle GenerateTexture(const Rml::Span<const Rml::byte> _source, const Rml::Vector2i _sourceDimensions) override
		{
			touch();
			return m_target.GenerateTexture(_source, _sourceDimensions);
		}

		bool UpdateTexture(const Rml::TextureHandle _texture, const Rml::Span<const Rml::byte> _source, const Rml::Vector2i _sourceDimensions) override
		{
			touch();
			return m_target.UpdateTexture(_texture, _source, _sourceDimensions);
		}

		void ReleaseTexture(const Rml::TextureHandle _texture) override
		{
			touch();
			m_target.ReleaseTexture(_texture);
		}

		Rml::LayerHandle PushLayer() override
		{
			touch();
			return m_target.PushLayer();
		}

		Rml::TextureHandle SaveLayerAsTexture() override
		{
			touch();
			return m_target.SaveLayerAsTexture();
		}

		Rml::CompiledFilterHandle SaveLayerAsMaskImage() override
		{
			touch();
			return m_target.SaveLayerAsMaskImage();
		}

		Rml::CompiledFilterHandle CompileFilter(const Rml::String& _name, const Rml::Dictionary& _parameters) override
		{
			touch();
			return m_target.CompileFilter(_name, _parameters);
		}

		void ReleaseFilter(const Rml::CompiledFilterHandle _filter) override
		{
			touch();
			m_target.ReleaseFilter(_filter);
		}

		Rml::CompiledShaderHandle CompileShader(const Rml::String& _name, const Rml::Dictionary& _parameters) override
		{
			touch();
			return m_target.CompileShader(_name, _parameters);
		}

		void ReleaseShader(const Rml::CompiledShaderHandle _shader) override
		{
			touch();
			m_target.ReleaseShader(_shader);
		}

		// for tests
		size_t pendingCommands() const { return m_pending.size(); }

	private:
		static constexpr uint64_t Seed = 1469598103934665603ULL;

		// A call that cannot wait: the draws before it go first, the rest of the frame goes straight through, and the
		// frame counts as changed (outside a frame, the next one does).
		void touch()
		{
			m_resourcesTouched = true;
			if (m_inFrame)
			{
				flush();
				m_passthrough = true;
			}
		}

		void record(std::function<void()> _call)
		{
			if (m_passthrough || !m_inFrame)
				_call();
			else
				m_pending.push_back(std::move(_call));
		}

		void flush()
		{
			for (const auto& call : m_pending)
				call();
			m_pending.clear();
		}

		void mixBytes(const void* _data, const size_t _size)
		{
			const auto* p = static_cast<const unsigned char*>(_data);
			for (size_t i = 0; i < _size; ++i)
			{
				m_hash ^= p[i];
				m_hash *= 1099511628211ULL;
			}
		}

		template<typename T>
		void mixOne(const T& _v)
		{
			static_assert(std::is_trivially_copyable_v<T>);
			mixBytes(&_v, sizeof(T));
		}

		template<typename... Args>
		void mix(const int _tag, const Args&... _args)
		{
			if (m_blindToDraws)
				return;
			mixOne(_tag);
			(mixOne(_args), ...);
		}

		Rml::RenderInterface& m_target;
		std::vector<std::function<void()>> m_pending;
		uint64_t m_hash = Seed;
		uint64_t m_shownHash = 0;
		bool m_haveShown = false;
		bool m_passthrough = false;
		bool m_inFrame = false;
		bool m_resourcesTouched = true;
		bool m_keepAll = false;
		bool m_blindToDraws = false;
		bool m_lastVerdictSame = false;
	};
}
