#include "frame_recorder.hpp"


#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

[[noreturn]] void fail(const char* message) {
  std::fprintf(stderr, "RML_FRAME_RECORDER_CONTRACT_FAIL %s\n", message);
  std::exit(1);
}

void require(bool condition, const char* message) {
  if (!condition) fail(message);
}

std::vector<Rml::Vertex> triangle() {
  return {
      {{0.0F, 0.0F}, {255, 255, 255, 255}, {0.0F, 0.0F}},
      {{1.0F, 0.0F}, {255, 255, 255, 255}, {1.0F, 0.0F}},
      {{0.0F, 1.0F}, {255, 255, 255, 255}, {0.0F, 1.0F}},
  };
}

[[nodiscard]] pulp::rml::FrameReceipt test_positive_lifetimes() {
  pulp::rml::CoreInstance core;
  pulp::rml::FrameRecorder recorder(core);
  auto vertices = triangle();
  const std::vector<int> indices{0, 1, 2};
  const auto geometry = recorder.CompileGeometry(
      Rml::Span<const Rml::Vertex>(vertices.data(), vertices.size()),
      Rml::Span<const int>(indices.data(), indices.size()));
  require(geometry != 0, "geometry_compile");
  const std::vector<Rml::byte> rgba{255, 255, 255, 255};
  const auto texture = recorder.GenerateTexture(
      Rml::Span<const Rml::byte>(rgba.data(), rgba.size()), {1, 1});
  require(texture != 0, "texture_generate");
  recorder.EnableScissorRegion(true);
  recorder.SetScissorRegion(Rml::Rectanglei::FromCorners({0, 0}, {4, 4}));
  recorder.RenderGeometry(geometry, {2.0F, 3.0F}, texture);
  require(recorder.receipt().draw_calls == 1, "draw_count");
  require(recorder.draw_calls().front().scissor_enabled, "scissor_state");
  require(recorder.draw_calls().front().texture == texture, "texture_handle");
  recorder.ReleaseGeometry(geometry);
  recorder.ReleaseTexture(texture);
  require(!recorder.receipt().failed, "positive_receipt_failed");
  return recorder.receipt();
}

void test_stale_handles_fail_closed() {
  pulp::rml::CoreInstance core;
  pulp::rml::FrameRecorder recorder(core);
  auto vertices = triangle();
  const std::vector<int> indices{0, 1, 2};
  const auto geometry = recorder.CompileGeometry(
      Rml::Span<const Rml::Vertex>(vertices.data(), vertices.size()),
      Rml::Span<const int>(indices.data(), indices.size()));
  recorder.ReleaseGeometry(geometry);
  recorder.RenderGeometry(geometry, {}, 0);
  require(recorder.receipt().failed, "stale_geometry_not_rejected");
  require(recorder.receipt().diagnostic == "stale_geometry_handle", "stale_geometry_diagnostic");

  pulp::rml::FrameRecorder texture_recorder(core);
  const std::vector<Rml::byte> rgba{0, 0, 0, 255};
  const auto texture = texture_recorder.GenerateTexture(
      Rml::Span<const Rml::byte>(rgba.data(), rgba.size()), {1, 1});
  texture_recorder.ReleaseTexture(texture);
  texture_recorder.ReleaseTexture(texture);
  require(texture_recorder.receipt().diagnostic == "stale_texture_release", "stale_texture_diagnostic");
}

void test_texture_loader_and_unsupported_feature() {
  pulp::rml::CoreInstance core;
  pulp::rml::FrameRecorder recorder(core);
  recorder.set_texture_loader([](std::string_view source)
      -> std::optional<pulp::rml::TextureImage> {
    if (source != "fixture.png") return std::nullopt;
    return pulp::rml::TextureImage{{1, 1}, {1, 2, 3, 255}};
  });
  Rml::Vector2i dimensions{};
  const auto texture = recorder.LoadTexture(dimensions, "fixture.png");
  require(texture != 0 && dimensions.x == 1 && dimensions.y == 1, "texture_loader");
  Rml::Matrix4f identity;
  recorder.SetTransform(&identity);
  require(recorder.receipt().diagnostic == "unsupported_render_feature:transform", "transform_diagnostic");
}

void test_teardown_and_context_isolation() {
  pulp::rml::CoreInstance left_core;
  pulp::rml::CoreInstance right_core;
  pulp::rml::FrameRecorder left(left_core);
  pulp::rml::FrameRecorder right(right_core);
  auto vertices = triangle();
  const std::vector<int> indices{0, 1, 2};
  const auto left_geometry = left.CompileGeometry(
      Rml::Span<const Rml::Vertex>(vertices.data(), vertices.size()),
      Rml::Span<const int>(indices.data(), indices.size()));
  const auto right_geometry = right.CompileGeometry(
      Rml::Span<const Rml::Vertex>(vertices.data(), vertices.size()),
      Rml::Span<const int>(indices.data(), indices.size()));
  require(left_geometry == 1 && right_geometry == 1, "context_handle_isolation");
  left.RenderGeometry(left_geometry, {}, 0);
  right.RenderGeometry(right_geometry, {}, 0);
  require(left.receipt().draw_calls == 1 && right.receipt().draw_calls == 1, "context_draw_isolation");
  left.teardown();
  left.RenderGeometry(left_geometry, {}, 0);
  require(left.receipt().diagnostic == "recorder_closed", "teardown_diagnostic");
  require(!right.receipt().failed, "peer_context_failed");
}

}  // namespace

int main() {
  const auto receipt = test_positive_lifetimes();
  test_stale_handles_fail_closed();
  test_texture_loader_and_unsupported_feature();
  test_teardown_and_context_isolation();
  std::printf("RML_FRAME_RECORDER_RECEIPT compiled_geometry=%zu released_geometry=%zu "
              "draw_calls=%zu generated_textures=%zu released_textures=%zu\n",
              receipt.compiled_geometry, receipt.released_geometry,
              receipt.draw_calls, receipt.generated_textures,
              receipt.released_textures);
  std::puts("RML_FRAME_RECORDER_CONTRACT_PASS");
}
