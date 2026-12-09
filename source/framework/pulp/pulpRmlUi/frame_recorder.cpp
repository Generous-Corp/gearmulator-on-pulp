#include "frame_recorder.hpp"

#include <algorithm>
#include <limits>

namespace pulp::rml {
namespace {

bool valid_dimensions(Rml::Vector2i dimensions) {
  return dimensions.x > 0 && dimensions.y > 0;
}

std::optional<std::size_t> rgba_size(Rml::Vector2i dimensions) {
  if (!valid_dimensions(dimensions)) return std::nullopt;
  const auto width = static_cast<std::size_t>(dimensions.x);
  const auto height = static_cast<std::size_t>(dimensions.y);
  if (height > std::numeric_limits<std::size_t>::max() / width / 4U)
    return std::nullopt;
  return width * height * 4U;
}

}  // namespace

FrameRecorder::FrameRecorder(pulp::rml::CoreInstance& core)
    : Rml::RenderInterface(), core_(core) {}

void FrameRecorder::begin_frame() {
  if (closed_) {
    fail("recorder_closed");
    return;
  }
  draws_.clear();
  receipt_.failed = false;
  receipt_.diagnostic.clear();
}

void FrameRecorder::teardown() {
  closed_ = true;
  geometry_.clear();
  textures_.clear();
  draws_.clear();
}

bool FrameRecorder::live() {
  if (closed_) {
    fail("recorder_closed");
    return false;
  }
  return true;
}

void FrameRecorder::fail(std::string_view diagnostic) {
  receipt_.failed = true;
  if (receipt_.diagnostic.empty()) receipt_.diagnostic = std::string(diagnostic);
}

void FrameRecorder::unsupported(std::string_view feature) {
  if (!live()) return;
  fail(std::string("unsupported_render_feature:") + std::string(feature));
}

bool FrameRecorder::has_geometry(Rml::CompiledGeometryHandle handle) const {
  return handle != 0 && geometry_.find(handle) != geometry_.end();
}

bool FrameRecorder::has_texture(Rml::TextureHandle handle) const {
  return handle != 0 && textures_.find(handle) != textures_.end();
}

Rml::CompiledGeometryHandle FrameRecorder::CompileGeometry(
    Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices) {
  if (!live()) return 0;
  if (vertices.empty() || indices.empty()) {
    fail("invalid_geometry:empty");
    return 0;
  }
  for (const int index : indices) {
    if (index < 0 || static_cast<std::size_t>(index) >= vertices.size()) {
      fail("invalid_geometry:index_out_of_range");
      return 0;
    }
  }
  const auto handle = next_geometry_++;
  geometry_.emplace(handle, Geometry{std::vector<Rml::Vertex>(vertices.begin(), vertices.end()),
                                     std::vector<int>(indices.begin(), indices.end())});
  ++receipt_.compiled_geometry;
  return handle;
}

void FrameRecorder::RenderGeometry(Rml::CompiledGeometryHandle geometry,
                                   Rml::Vector2f translation,
                                   Rml::TextureHandle texture) {
  if (!live()) return;
  if (!has_geometry(geometry)) {
    fail("stale_geometry_handle");
    return;
  }
  if (texture != 0 && !has_texture(texture)) {
    fail("stale_texture_handle");
    return;
  }
  draws_.push_back({geometry, translation, texture, scissor_enabled_, scissor_});
  ++receipt_.draw_calls;
}

void FrameRecorder::ReleaseGeometry(Rml::CompiledGeometryHandle geometry) {
  if (!live()) return;
  if (!has_geometry(geometry)) {
    fail("stale_geometry_release");
    return;
  }
  geometry_.erase(geometry);
  ++receipt_.released_geometry;
}

Rml::TextureHandle FrameRecorder::LoadTexture(Rml::Vector2i& dimensions,
                                              const Rml::String& source) {
  if (!live()) return 0;
  if (!texture_loader_) {
    fail("texture_loader_unconfigured");
    return 0;
  }
  const auto image = texture_loader_(source);
  if (!image || !rgba_size(image->dimensions) ||
      image->rgba.size() != *rgba_size(image->dimensions)) {
    fail("invalid_texture_asset");
    return 0;
  }
  dimensions = image->dimensions;
  const auto handle = next_texture_++;
  textures_.emplace(handle, Texture{image->dimensions, image->rgba, std::string(source)});
  ++receipt_.loaded_textures;
  return handle;
}

Rml::TextureHandle FrameRecorder::GenerateTexture(Rml::Span<const Rml::byte> source,
                                                  Rml::Vector2i dimensions) {
  if (!live()) return 0;
  const auto expected = rgba_size(dimensions);
  if (!expected || source.size() != *expected) {
    fail("invalid_generated_texture");
    return 0;
  }
  const auto handle = next_texture_++;
  textures_.emplace(handle, Texture{dimensions, std::vector<Rml::byte>(source.begin(), source.end()), {}});
  ++receipt_.generated_textures;
  return handle;
}

void FrameRecorder::ReleaseTexture(Rml::TextureHandle texture) {
  if (!live()) return;
  if (!has_texture(texture)) {
    fail("stale_texture_release");
    return;
  }
  textures_.erase(texture);
  ++receipt_.released_textures;
}

void FrameRecorder::EnableScissorRegion(bool enable) {
  if (!live()) return;
  scissor_enabled_ = enable;
}

void FrameRecorder::SetScissorRegion(Rml::Rectanglei region) {
  if (!live()) return;
  scissor_ = region;
}

void FrameRecorder::EnableClipMask(bool) { unsupported("clip_mask"); }
void FrameRecorder::RenderToClipMask(Rml::ClipMaskOperation, Rml::CompiledGeometryHandle, Rml::Vector2f) {
  unsupported("clip_mask_geometry");
}
void FrameRecorder::SetTransform(const Rml::Matrix4f*) { unsupported("transform"); }
Rml::LayerHandle FrameRecorder::PushLayer() {
  unsupported("layer");
  return 0;
}
void FrameRecorder::CompositeLayers(Rml::LayerHandle, Rml::LayerHandle, Rml::BlendMode,
                                    Rml::Span<const Rml::CompiledFilterHandle>) {
  unsupported("layer_composite");
}
void FrameRecorder::PopLayer() { unsupported("layer"); }
Rml::TextureHandle FrameRecorder::SaveLayerAsTexture() {
  unsupported("layer_texture");
  return 0;
}
Rml::CompiledFilterHandle FrameRecorder::SaveLayerAsMaskImage() {
  unsupported("mask_image");
  return 0;
}
Rml::CompiledFilterHandle FrameRecorder::CompileFilter(const Rml::String&, const Rml::Dictionary&) {
  unsupported("filter");
  return 0;
}
void FrameRecorder::ReleaseFilter(Rml::CompiledFilterHandle) { unsupported("filter"); }
Rml::CompiledShaderHandle FrameRecorder::CompileShader(const Rml::String&, const Rml::Dictionary&) {
  unsupported("shader");
  return 0;
}
void FrameRecorder::RenderShader(Rml::CompiledShaderHandle, Rml::CompiledGeometryHandle,
                                 Rml::Vector2f, Rml::TextureHandle) {
  unsupported("shader");
}
void FrameRecorder::ReleaseShader(Rml::CompiledShaderHandle) { unsupported("shader"); }

}  // namespace pulp::rml
