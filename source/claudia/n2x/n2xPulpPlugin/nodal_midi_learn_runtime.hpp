#pragma once

// MIDI Learn as it runs inside a plug-in instance: the mappings in force, the
// learning gesture, and the verdict on each incoming event, shared between the
// audio thread that sees the events and the UI thread that edits the mappings.
// Nothing here knows the processor or the host surface; the audio thread's
// caller supplies what applying a mapping does. The rules themselves are in
// nodal_midi_learn.hpp.
//
// The UI thread publishes immutable snapshots (the preset with the input
// sources, and the learning session). The audio thread reads them through one
// generation counter and never takes a lock for longer than a pointer copy.
// Retired snapshots stay alive on the UI side until later publications push
// them out, so the audio thread is never the one to free a preset.

#include "nodal_midi_learn.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace pulp_importer_native_nodal {

enum class NodalLearnVerdict : uint8_t {
  // The event goes on to the device as usual.
  Pass,
  // MIDI Learn took the event: a mapping applied it, or a learning gesture read it.
  Consumed
};

class NodalMidiLearnRuntime {
 public:
  struct Snapshot {
    NodalLearnPreset preset;
    uint8_t sources = kNodalLearnDefaultSources;
  };

  NodalMidiLearnRuntime()
      : current_(std::make_shared<const Snapshot>()), audio_snapshot_(current_) {}

  // ---- UI thread -------------------------------------------------------

  // The mappings and sources in force, shared and never changed in place.
  std::shared_ptr<const Snapshot> snapshot() const {
    std::scoped_lock lock(mutex_);
    return current_;
  }
  NodalLearnPreset preset() const { return snapshot()->preset; }
  uint8_t input_sources() const { return snapshot()->sources; }
  uint32_t generation() const { return generation_.load(std::memory_order_acquire); }

  // The mappings change: the audio thread uses them from its next block.
  void set_preset(NodalLearnPreset preset) {
    std::scoped_lock lock(mutex_);
    publish_locked(std::make_shared<const Snapshot>(Snapshot{std::move(preset), current_->sources}),
                   session_);
  }
  void set_input_sources(uint8_t sources) {
    std::scoped_lock lock(mutex_);
    publish_locked(std::make_shared<const Snapshot>(Snapshot{current_->preset, sources}), session_);
  }
  // A restored state brings both at once.
  void set_state(NodalLearnPreset preset, uint8_t sources) {
    std::scoped_lock lock(mutex_);
    publish_locked(std::make_shared<const Snapshot>(Snapshot{std::move(preset), sources}), session_);
  }

  // The mode the editor shows its overlays in. Leaving it ends a learning gesture.
  bool mode() const { return mode_.load(std::memory_order_acquire); }
  void set_mode(bool on) {
    if (mode_.exchange(on, std::memory_order_acq_rel) == on) return;
    if (!on) cancel_learning();
    generation_.fetch_add(1, std::memory_order_release);
  }

  // The next events that come in teach `param` its controller.
  void start_learning(std::string param) {
    auto session = std::make_shared<Session>();
    session->learner.start(std::move(param));
    session->param = session->learner.param();
    std::scoped_lock lock(mutex_);
    publish_locked(current_, std::move(session));
  }
  void cancel_learning() {
    std::scoped_lock lock(mutex_);
    if (!session_) return;
    publish_locked(current_, nullptr);
  }
  bool learning() const {
    std::scoped_lock lock(mutex_);
    return session_ && !session_->done.load(std::memory_order_acquire);
  }
  std::string learning_param() const {
    std::scoped_lock lock(mutex_);
    return session_ ? session_->param : std::string{};
  }
  // The mapping a finished gesture produced, once; the gesture is then over.
  std::optional<NodalLearnMapping> take_learned() {
    std::scoped_lock lock(mutex_);
    if (!session_ || !session_->done.load(std::memory_order_acquire)) return std::nullopt;
    auto mapping = std::move(session_->result);
    publish_locked(current_, nullptr);
    return mapping;
  }

  // ---- audio thread ----------------------------------------------------

  // Once at the start of a block: take up whatever the UI published.
  void begin_block() {
    const auto generation = generation_.load(std::memory_order_acquire);
    if (generation == audio_generation_) return;
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) return;  // the next block takes it
    audio_snapshot_ = current_;
    audio_session_ = session_;
    audio_generation_ = generation;
  }
  const Snapshot& audio_snapshot() const { return *audio_snapshot_; }

  // The verdict on one short event. `host` says whether it came from the host
  // (otherwise from a physical port). `apply(mapping, message)` is called for an
  // event a learned mapping takes.
  template <class Apply>
  NodalLearnVerdict handle(const NodalMidiMessage& message, bool host, Apply&& apply) {
    if (!audio_snapshot_) return NodalLearnVerdict::Pass;
    const uint8_t bit = host ? kNodalLearnSourceHost : kNodalLearnSourcePhysical;
    if (!(audio_snapshot_->sources & bit)) return NodalLearnVerdict::Pass;
    if (audio_session_) {
      if (!audio_session_->done.load(std::memory_order_acquire)) {
        if (auto mapping = audio_session_->learner.feed(message)) {
          audio_session_->result = std::move(*mapping);
          audio_session_->done.store(true, std::memory_order_release);
          // the editor takes the mapping at its next frame, which this asks for
          generation_.fetch_add(1, std::memory_order_release);
        }
      }
      return NodalLearnVerdict::Consumed;
    }
    if (const auto* mapping = audio_snapshot_->preset.find(message)) {
      apply(*mapping, message);
      return NodalLearnVerdict::Consumed;
    }
    return NodalLearnVerdict::Pass;
  }

 private:
  struct Session {
    NodalLearner learner;  // touched by the audio thread once published
    std::string param;
    std::atomic<bool> done{false};
    NodalLearnMapping result;
  };

  void publish_locked(std::shared_ptr<const Snapshot> snapshot, std::shared_ptr<Session> session) {
    retired_snapshots_.push_back(std::move(current_));
    retired_sessions_.push_back(std::move(session_));
    if (retired_snapshots_.size() > kRetired) retired_snapshots_.erase(retired_snapshots_.begin());
    if (retired_sessions_.size() > kRetired) retired_sessions_.erase(retired_sessions_.begin());
    current_ = std::move(snapshot);
    session_ = std::move(session);
    generation_.fetch_add(1, std::memory_order_release);
  }

  static constexpr std::size_t kRetired = 8;
  mutable std::mutex mutex_;
  std::shared_ptr<const Snapshot> current_;
  std::shared_ptr<Session> session_;
  std::vector<std::shared_ptr<const Snapshot>> retired_snapshots_;
  std::vector<std::shared_ptr<Session>> retired_sessions_;
  std::atomic<uint32_t> generation_{1};
  std::atomic<bool> mode_{false};
  // the audio thread's own references
  std::shared_ptr<const Snapshot> audio_snapshot_;
  std::shared_ptr<Session> audio_session_;
  uint32_t audio_generation_ = 0;
};

// ---- the files MIDI Learn keeps --------------------------------------------

// Where the original keeps MIDI Learn's presets and the default mappings:
// <documents>/The Usual Suspects/NodalRed2x/config/midilearn. TUS_DATA_FOLDER
// stands in for the documents folder, as it does for the patch manager.
inline std::filesystem::path nodal_learn_folder() {
  std::filesystem::path root;
  if (const char* folder = std::getenv("TUS_DATA_FOLDER"); folder && *folder) {
    root = folder;
  } else {
#if defined(_WIN32)
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    root = std::filesystem::path(home ? home : ".") / "Documents";
  }
  return root / "The Usual Suspects" / "NodalRed2x" / "config" / "midilearn";
}
inline std::filesystem::path nodal_learn_default_file() { return nodal_learn_folder() / "__default.json"; }

// The text of a file, or nothing when it cannot be read.
inline std::optional<std::string> nodal_learn_read_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::nullopt;
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

// The preset in a file; false (preset untouched) for a file that is missing or not a preset.
inline bool nodal_learn_load_preset(const std::filesystem::path& path, NodalLearnPreset& preset) {
  const auto text = nodal_learn_read_file(path);
  return text && preset.from_json(*text);
}

// Writes the preset next to its final name and renames it into place, so a
// reader never sees half a file.
inline bool nodal_learn_save_preset(const std::filesystem::path& path, const NodalLearnPreset& preset) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  const auto temporary = std::filesystem::path(path.string() + ".tmp");
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << preset.to_json();
    if (!out.good()) return false;
  }
  std::filesystem::rename(temporary, path, ec);
  if (ec) {
    std::filesystem::remove(temporary, ec);
    return false;
  }
  return true;
}

}  // namespace pulp_importer_native_nodal
