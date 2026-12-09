#pragma once

#include "rml_api_compat.hpp"
#include <RmlUi/Core/RenderInterface.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace pulp::rml {

struct TextureImage final {
  Rml::Vector2i dimensions{};
  std::vector<Rml::byte> rgba;
};

struct DrawCall final {
  Rml::CompiledGeometryHandle geometry = 0;
  Rml::Vector2f translation{};
  Rml::TextureHandle texture = 0;
  bool scissor_enabled = false;
  Rml::Rectanglei scissor{};
};

struct FrameReceipt final {
  std::size_t compiled_geometry = 0;
  std::size_t released_geometry = 0;
  std::size_t draw_calls = 0;
  std::size_t loaded_textures = 0;
  std::size_t generated_textures = 0;
  std::size_t released_textures = 0;
  bool failed = false;
  std::string diagnostic;
};

/// Private compatibility seam: records the RmlUi render contract without
/// pretending to be a Skia/Dawn renderer. Handles own copied resource data
/// until the matching Release callback, and every invalid lifetime is typed.
class FrameRecorder final : public Rml::RenderInterface {
public:
  using TextureLoader = std::function<std::optional<TextureImage>(std::string_view)>;

  explicit FrameRecorder(pulp::rml::CoreInstance& core);
  ~FrameRecorder() override = default;

  void begin_frame();
  void teardown();
  [[nodiscard]] const FrameReceipt& receipt() const noexcept { return receipt_; }
  [[nodiscard]] const std::vector<DrawCall>& draw_calls() const noexcept { return draws_; }
  [[nodiscard]] bool ok() const noexcept { return !receipt_.failed && !closed_; }
  void set_texture_loader(TextureLoader loader) { texture_loader_ = std::move(loader); }

  Rml::CompiledGeometryHandle CompileGeometry(
      Rml::Span<const Rml::Vertex> vertices,
      Rml::Span<const int> indices) override;
  void RenderGeometry(Rml::CompiledGeometryHandle geometry,
                      Rml::Vector2f translation,
                      Rml::TextureHandle texture) override;
  void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;
  Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions,
                                 const Rml::String& source) override;
  Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source,
                                     Rml::Vector2i dimensions) override;
  void ReleaseTexture(Rml::TextureHandle texture) override;
  void EnableScissorRegion(bool enable) override;
  void SetScissorRegion(Rml::Rectanglei region) override;

  void EnableClipMask(bool enable) override;
  void RenderToClipMask(Rml::ClipMaskOperation operation,
                        Rml::CompiledGeometryHandle geometry,
                        Rml::Vector2f translation) override;
  void SetTransform(const Rml::Matrix4f* transform) override;
  Rml::LayerHandle PushLayer() override;
  void CompositeLayers(Rml::LayerHandle source, Rml::LayerHandle destination,
                       Rml::BlendMode blend_mode,
                       Rml::Span<const Rml::CompiledFilterHandle> filters) override;
  void PopLayer() override;
  Rml::TextureHandle SaveLayerAsTexture() override;
  Rml::CompiledFilterHandle SaveLayerAsMaskImage() override;
  Rml::CompiledFilterHandle CompileFilter(const Rml::String& name,
                                          const Rml::Dictionary& parameters) override;
  void ReleaseFilter(Rml::CompiledFilterHandle filter) override;
  Rml::CompiledShaderHandle CompileShader(const Rml::String& name,
                                          const Rml::Dictionary& parameters) override;
  void RenderShader(Rml::CompiledShaderHandle shader,
                    Rml::CompiledGeometryHandle geometry,
                    Rml::Vector2f translation,
                    Rml::TextureHandle texture) override;
  void ReleaseShader(Rml::CompiledShaderHandle shader) override;

private:
  struct Geometry final {
    std::vector<Rml::Vertex> vertices;
    std::vector<int> indices;
  };
  struct Texture final {
    Rml::Vector2i dimensions{};
    std::vector<Rml::byte> rgba;
    std::string source;
  };

  bool live();
  void fail(std::string_view diagnostic);
  void unsupported(std::string_view feature);
  bool has_geometry(Rml::CompiledGeometryHandle handle) const;
  bool has_texture(Rml::TextureHandle handle) const;
  pulp::rml::CoreInstance& core_;
  std::unordered_map<Rml::CompiledGeometryHandle, Geometry> geometry_;
  std::unordered_map<Rml::TextureHandle, Texture> textures_;
  std::vector<DrawCall> draws_;
  TextureLoader texture_loader_;
  FrameReceipt receipt_{};
  Rml::CompiledGeometryHandle next_geometry_ = 1;
  Rml::TextureHandle next_texture_ = 1;
  bool scissor_enabled_ = false;
  Rml::Rectanglei scissor_{};
  bool closed_ = false;
};

}  // namespace pulp::rml
