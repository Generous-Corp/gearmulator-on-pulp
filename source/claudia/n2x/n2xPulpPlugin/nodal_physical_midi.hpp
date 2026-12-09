#pragma once
#include "nodal_midi_ports.hpp"
#include "nodal_physical_sysex_input.hpp"
#include "nodal_wake_signal.hpp"
#include <pulp/midi/buffer.hpp>
#include <pulp/midi/device.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string_view>
#include <thread>
namespace pulp_importer_native_nodal {
class NodalPhysicalMidi final {
public:
  static NodalPhysicalMidi& instance() {
    static NodalPhysicalMidi value;
    return value;
  }

  explicit NodalPhysicalMidi(std::unique_ptr<pulp::midi::MidiSystem> system = {})
      : system_(std::move(system)), worker_([this] { send_loop(); }) {}
  ~NodalPhysicalMidi() {
    {
      std::scoped_lock lock(mutex_);
      input_sysex_->next_connection();
      if (input_) input_->close();
      if (output_) output_->close();
      input_.reset(); output_.reset();
      stop_.store(true, std::memory_order_release);
    }
    wake_.notify();
    if (worker_.joinable()) worker_.join();
  }

  NodalMidiPorts snapshot(NodalMidiDirection direction, bool refresh = false) {
    std::scoped_lock lock(mutex_);
    if (refresh) refresh_locked(direction);
    return direction == NodalMidiDirection::Input ? inputs_ : outputs_;
  }

  std::pair<std::string, std::string> selected_ids() const {
    std::scoped_lock lock(mutex_);
    return {inputs_.selected_id, outputs_.selected_id};
  }

  uint64_t generation() const noexcept { return ui_generation_.load(std::memory_order_acquire); }

  template<class Sink>
  void drain_sysex(Sink&& sink) noexcept { input_sysex_->drain(std::forward<Sink>(sink)); }
  NodalPhysicalSysex::Counters sysex_counters() const noexcept { return input_sysex_->counters(); }

  bool select(NodalMidiDirection direction, std::string_view id) {
    std::scoped_lock lock(mutex_);
    ui_generation_.fetch_add(1, std::memory_order_release);
    uint64_t input_connection = 0;
    auto& cache = direction == NodalMidiDirection::Input ? inputs_ : outputs_;
    if (direction == NodalMidiDirection::Input) {
      input_connection = input_sysex_->next_connection();
      if (input_) input_->close();
      input_.reset();
    } else {
      if (output_) output_->close();
      output_.reset();
    }
    cache.selected_id.clear();
    cache.error.clear();
    if (id.empty()) return true;
    refresh_locked(direction);
    const auto port = std::find_if(cache.ports.begin(), cache.ports.end(),
        [id](const auto& candidate) { return candidate.id == id; });
    bool opened = false;
    if (port != cache.ports.end() && system_) {
      if (direction == NodalMidiDirection::Input) {
        auto input = system_->create_input();
        if (input && bind_physical_sysex_input(*input, input_sysex_, input_connection) &&
            input->open(port->id, [this](const pulp::midi::MidiEvent& event) {
              const auto head = input_head_.load(std::memory_order_relaxed);
              const auto tail = input_tail_.load(std::memory_order_acquire);
              if (head - tail >= kMaxQueuedEvents) return;
              input_ring_[head % kMaxQueuedEvents] = event;
              input_head_.store(head + 1, std::memory_order_release);
            })) {
          input_ = std::move(input); opened = true;
        }
      } else {
        auto output = system_->create_output();
        if (output && output->open(port->id)) { output_ = std::move(output); opened = true; }
      }
    }
    if (!opened && direction == NodalMidiDirection::Input)
      input_sysex_->next_connection();
    if (opened) cache.selected_id = id;
    else cache.error = std::string("Failed to open MIDI ") +
        (direction == NodalMidiDirection::Input ? "Input" : "Output") +
        ". Make sure the device is connected and not already in use by another program.";
    return opened;
  }

  void drain_into(pulp::midi::MidiBuffer& buffer) {
    auto tail = input_tail_.load(std::memory_order_relaxed);
    const auto head = input_head_.load(std::memory_order_acquire);
    while (tail != head) {
      auto event = std::move(input_ring_[tail % kMaxQueuedEvents]);
      input_tail_.store(++tail, std::memory_order_release);
      event.sample_offset = 0;
      // Never grow the host-owned MIDI vector from the real-time callback.
      // Format adapters reserve this capacity; if they do not, dropping the
      // physical event is safer than allocating on the audio thread.
      if (buffer.event_capacity() > buffer.size()) buffer.add(std::move(event));
    }
  }

  void send_output(const pulp::midi::MidiEvent& event) {
    const auto head = output_head_.load(std::memory_order_relaxed);
    const auto tail = output_tail_.load(std::memory_order_acquire);
    if (head - tail >= kMaxQueuedEvents) return;
    output_ring_[head % kMaxQueuedEvents] = event;
    output_head_.store(head + 1, std::memory_order_release);
    // Called from the audio callback: no lock, and a system call only when
    // the sender is parked.
    wake_.notify();
  }

private:
  static constexpr std::size_t kMaxQueuedEvents = 256;
  void refresh_locked(NodalMidiDirection direction) {
    ui_generation_.fetch_add(1, std::memory_order_release);
    ensure_system_locked();
    auto& cache = direction == NodalMidiDirection::Input ? inputs_ : outputs_;
    const auto ports = system_ ? (direction == NodalMidiDirection::Input ?
        system_->enumerate_inputs() : system_->enumerate_outputs()) :
        std::vector<pulp::midi::MidiPortInfo>{};
    cache.ports.clear();
    bool selected_present = cache.selected_id.empty();
    for (const auto& port : ports) {
      cache.ports.push_back({port.id, port.name});
      selected_present |= port.id == cache.selected_id;
    }
    if (!selected_present) {
      if (direction == NodalMidiDirection::Input) {
        input_sysex_->next_connection();
        if (input_) input_->close();
        input_.reset();
      } else {
        if (output_) output_->close();
        output_.reset();
      }
      cache.selected_id.clear();
      cache.error = "Selected MIDI device is no longer available.";
    }
  }
  void ensure_system_locked() {
    if (!system_) system_ = pulp::midi::create_midi_system();
  }
  // Sleeps until send_output() queues an event or the instance stops. A
  // short timed wait here (5 ms, say) wakes every process that loads the
  // plug-in ~150-200 times a second, with or without a MIDI output selected.
  // The backstop only bounds a missed post; notify() cannot lose one.
  void send_loop() {
    for (;;) {
      wake_.wait_until([this] {
        return stop_.load(std::memory_order_acquire) ||
               output_tail_.load(std::memory_order_acquire) !=
                   output_head_.load(std::memory_order_acquire);
      }, std::chrono::steady_clock::now() + std::chrono::seconds(10));
      auto tail = output_tail_.load(std::memory_order_relaxed);
      const auto head = output_head_.load(std::memory_order_acquire);
      while (tail != head) {
        auto event = std::move(output_ring_[tail % kMaxQueuedEvents]);
        output_tail_.store(++tail, std::memory_order_release);
        std::scoped_lock output_lock(mutex_);
        if (output_) output_->send(event);
      }
      if (stop_.load(std::memory_order_acquire) &&
          output_tail_.load(std::memory_order_acquire) ==
              output_head_.load(std::memory_order_acquire))
        return;
    }
  }
  mutable std::mutex mutex_;
  NodalMidiPorts inputs_, outputs_;
  std::atomic<uint64_t> ui_generation_{1};
  std::shared_ptr<NodalPhysicalSysex> input_sysex_ = std::make_shared<NodalPhysicalSysex>();
  std::unique_ptr<pulp::midi::MidiSystem> system_;
  std::unique_ptr<pulp::midi::MidiInput> input_;
  std::unique_ptr<pulp::midi::MidiOutput> output_;
  std::array<pulp::midi::MidiEvent, kMaxQueuedEvents> input_ring_{};
  std::array<pulp::midi::MidiEvent, kMaxQueuedEvents> output_ring_{};
  std::atomic<uint32_t> input_head_{0}, input_tail_{0};
  std::atomic<uint32_t> output_head_{0}, output_tail_{0};
  NodalWakeSignal wake_;
  std::atomic<bool> stop_{false};
  std::thread worker_;
};
} // namespace pulp_importer_native_nodal
