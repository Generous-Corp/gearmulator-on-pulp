// Idle-wakeup and per-thread CPU probe for an AUv2 instrument.
//
// Loads exactly the given AU executable (or an installed component when no
// executable is given), renders 44.1 kHz / 512-frame blocks on a thread paced
// like a device callback, and measures two phases:
//   idle  - audio running, no input
//   note  - audio running, one held note (C4, velocity 100)
//   stopped (optional, --stopped-s) - instance alive, host not rendering
// With --fast-pull-blocks N it instead renders N blocks back to back, as
// fast as the plug-in returns, WITHOUT the offline-render property (a host
// bouncing faster than real time). C4 is held from block 40; the blocks
// from 50 on must all sound, at C4's pitch.
// For each phase it reports process wakeups per second (interrupt plus
// package-idle wakeups, the counters Activity Monitor and powermetrics use),
// CPU per thread (by thread id and name), late blocks, and the level and pitch
// of the rendered audio. Per-thread wakeup counts are not readable without
// root; wakeups are process-wide and attributed by per-thread CPU and by
// changing one thread at a time.
//
// The probe itself adds one wakeup per rendered block (~86/s). It takes no
// counter samples during a phase, so it adds no other wakeups.
//
// Exit codes: 0 pass, 1 a bound was exceeded or audio was wrong, 2 usage,
// 3 load/initialize failure, 77 no ROM configured (PULP_NODAL_ROM unset and
// --allow-no-rom not given).

#include <AudioToolbox/AudioToolbox.h>
#include <AudioToolbox/AudioWorkInterval.h>
#include <os/workgroup.h>
#include <dlfcn.h>
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <sys/resource.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
constexpr UInt32 kFrames = 512;
double kRate = 44100.0;  // --rate

mach_timebase_info_data_t g_timebase{};
uint64_t mach_to_ns(uint64_t t) { return t * g_timebase.numer / g_timebase.denom; }

struct ThreadSample { std::string name; uint64_t cpu_ns = 0; };

std::map<uint64_t, ThreadSample> thread_table() {
  std::map<uint64_t, ThreadSample> out;
  thread_act_array_t threads = nullptr;
  mach_msg_type_number_t count = 0;
  if (task_threads(mach_task_self(), &threads, &count) != KERN_SUCCESS) return out;
  for (mach_msg_type_number_t i = 0; i < count; ++i) {
    thread_identifier_info_data_t ident{};
    mach_msg_type_number_t n = THREAD_IDENTIFIER_INFO_COUNT;
    uint64_t tid = 0;
    if (thread_info(threads[i], THREAD_IDENTIFIER_INFO,
                    reinterpret_cast<thread_info_t>(&ident), &n) == KERN_SUCCESS)
      tid = ident.thread_id;
    thread_extended_info_data_t ext{};
    n = THREAD_EXTENDED_INFO_COUNT;
    ThreadSample sample;
    if (thread_info(threads[i], THREAD_EXTENDED_INFO,
                    reinterpret_cast<thread_info_t>(&ext), &n) == KERN_SUCCESS)
      sample.name = ext.pth_name;
    thread_basic_info_data_t basic{};
    n = THREAD_BASIC_INFO_COUNT;
    if (thread_info(threads[i], THREAD_BASIC_INFO,
                    reinterpret_cast<thread_info_t>(&basic), &n) == KERN_SUCCESS)
      sample.cpu_ns = (uint64_t(basic.user_time.seconds) + basic.system_time.seconds) * 1000000000ull +
                      (uint64_t(basic.user_time.microseconds) + basic.system_time.microseconds) * 1000ull;
    out[tid] = sample;
    mach_port_deallocate(mach_task_self(), threads[i]);
  }
  vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(threads),
                count * sizeof(thread_act_t));
  return out;
}

struct ProcessSample {
  Clock::time_point t;
  uint64_t wakeups = 0, cpu_ns = 0, interrupt = 0, pkg_idle = 0;
  std::map<uint64_t, ThreadSample> threads;
};

ProcessSample sample_process() {
  ProcessSample s;
  rusage_info_v4 ru{};
  if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t*>(&ru)) == 0) {
    s.wakeups = ru.ri_interrupt_wkups + ru.ri_pkg_idle_wkups;
    s.interrupt = ru.ri_interrupt_wkups;
    s.pkg_idle = ru.ri_pkg_idle_wkups;
    s.cpu_ns = mach_to_ns(ru.ri_user_time + ru.ri_system_time);
  }
  s.threads = thread_table();
  s.t = Clock::now();
  return s;
}

std::string json_escape(const std::string& in) {
  std::string out;
  for (char c : in) {
    if (c == '"' || c == '\\') { out += '\\'; out += c; }
    else if (static_cast<unsigned char>(c) < 0x20) out += ' ';
    else out += c;
  }
  return out;
}

// Dominant frequency of a mono window: Hann-windowed DFT magnitude peak over
// 30 Hz - 4 kHz with parabolic interpolation. Enough to prove "same pitch"
// between two renders of one held note; not a pitch tracker.
double dominant_hz(const std::vector<float>& x) {
  const std::size_t n = std::min<std::size_t>(x.size(), 16384);
  if (n < 1024) return 0.0;
  const std::size_t start = x.size() - n;
  const double bin_hz = kRate / static_cast<double>(n);
  const auto lo = static_cast<std::size_t>(30.0 / bin_hz);
  const auto hi = static_cast<std::size_t>(4000.0 / bin_hz);
  std::vector<double> w(n);
  for (std::size_t i = 0; i < n; ++i)
    w[i] = x[start + i] * (0.5 - 0.5 * std::cos(2.0 * M_PI * i / (n - 1)));
  std::vector<double> mag(hi + 2, 0.0);
  for (std::size_t k = lo; k <= hi + 1; ++k) {
    double re = 0, im = 0;
    const double step = -2.0 * M_PI * k / n;
    for (std::size_t i = 0; i < n; ++i) { re += w[i] * std::cos(step * i); im += w[i] * std::sin(step * i); }
    mag[k] = std::hypot(re, im);
  }
  std::size_t best = lo;
  for (std::size_t k = lo; k <= hi; ++k) if (mag[k] > mag[best]) best = k;
  if (best <= lo || best >= hi) return best * bin_hz;
  const double a = mag[best - 1], b = mag[best], c = mag[best + 1];
  const double denom = a - 2 * b + c;
  const double offset = denom == 0 ? 0.0 : 0.5 * (a - c) / denom;
  return (best + offset) * bin_hz;
}

struct Renderer {
  AudioUnit unit = nullptr;
  std::atomic<bool> stop{false};
  std::atomic<bool> capture{false};
  std::atomic<uint64_t> blocks{0}, late{0};
  std::atomic<int> error{0};
  std::mutex capture_mutex;
  std::vector<float> captured;
  std::vector<double> render_us;
  std::thread thread;

  bool realtime = false;

  // Give the render thread a time-constraint policy shaped like a CoreAudio
  // IO thread (one block period, a quarter of it as computation), as a real
  // host does, so a load test measures the plug-in rather than a starved host.
  static void make_realtime() {
    const double ticks_per_ns = double(g_timebase.denom) / g_timebase.numer;
    const double period_ns = kFrames / kRate * 1e9;
    thread_time_constraint_policy_data_t policy{};
    policy.period = uint32_t(period_ns * ticks_per_ns);
    policy.computation = uint32_t(period_ns / 4 * ticks_per_ns);
    policy.constraint = uint32_t(period_ns * ticks_per_ns);
    policy.preemptible = TRUE;
    const auto thread = mach_thread_self();
    thread_policy_set(thread, THREAD_TIME_CONSTRAINT_POLICY,
                      reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    mach_port_deallocate(mach_task_self(), thread);
  }

  void start() {
    thread = std::thread([this] {
      pthread_setname_np("probe-audio-callback");
      if (realtime) make_realtime();
      float left[kFrames], right[kFrames];
      struct { UInt32 count; AudioBuffer buffers[2]; } list{};
      double sample_time = 0;
      const auto period = std::chrono::duration_cast<Clock::duration>(
          std::chrono::duration<double>(kFrames / kRate));
      auto due = Clock::now();
      while (!stop.load()) {
        std::fill_n(left, kFrames, 0.0f);
        std::fill_n(right, kFrames, 0.0f);
        list.count = 2;
        list.buffers[0] = {1, sizeof(left), left};
        list.buffers[1] = {1, sizeof(right), right};
        AudioTimeStamp ts{};
        ts.mFlags = kAudioTimeStampSampleTimeValid;
        ts.mSampleTime = sample_time;
        AudioUnitRenderActionFlags flags = 0;
        const auto t0 = Clock::now();
        const OSStatus result = AudioUnitRender(unit, &flags, &ts, 0, kFrames,
                                                reinterpret_cast<AudioBufferList*>(&list));
        const auto t1 = Clock::now();
        if (result != noErr) { error = result; break; }
        const bool is_late = t1 > due + period;
        blocks++;
        late += is_late;
        if (capture.load()) {
          std::lock_guard<std::mutex> lock(capture_mutex);
          for (UInt32 i = 0; i < kFrames; ++i) captured.push_back(0.5f * (left[i] + right[i]));
          render_us.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
        }
        sample_time += kFrames;
        due += period;
        if (Clock::now() > due + period) due = Clock::now();  // resync, never burst
        std::this_thread::sleep_until(due);
      }
    });
  }
  void join() { stop = true; if (thread.joinable()) thread.join(); }
};

struct PhaseResult {
  std::string name;
  double wall_s = 0, wakeups_per_s = 0, mean_wakeups_per_s = 0, interrupt_per_s = 0, pkg_idle_per_s = 0, process_cpu_pct = 0;
  uint64_t blocks = 0, late = 0, silent_blocks = 0;
  double rms = 0, peak = 0, hz = 0, render_p50_us = 0, render_p99_us = 0, render_max_us = 0;
  uint64_t nonfinite = 0;
  std::vector<std::pair<uint64_t, std::pair<std::string, double>>> threads;  // tid -> (name, cpu%)
};

PhaseResult run_phase(Renderer& r, const std::string& name, double seconds) {
  {
    std::lock_guard<std::mutex> lock(r.capture_mutex);
    r.captured.clear();
    r.render_us.clear();
  }
  const auto b0 = r.blocks.load(), l0 = r.late.load();
  r.capture = true;
  const auto a = sample_process();
  // One-second windows; the gate reads their median so a burst of
  // unrelated scheduler activity in one window cannot move it.
  std::vector<double> window_rates;
  const auto window_count = std::max(1, int(std::lround(seconds)));
  uint64_t previous = a.wakeups;
  auto window_start = a.t;
  for (int w = 0; w < window_count; ++w) {
    std::this_thread::sleep_until(a.t + std::chrono::duration_cast<Clock::duration>(
                                            std::chrono::duration<double>(seconds * (w + 1) / window_count)));
    rusage_info_v4 ru{};
    const auto now = Clock::now();
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t*>(&ru)) == 0) {
      const uint64_t total = ru.ri_interrupt_wkups + ru.ri_pkg_idle_wkups;
      window_rates.push_back(double(total - previous) / std::chrono::duration<double>(now - window_start).count());
      previous = total;
      window_start = now;
    }
  }
  const auto b = sample_process();
  r.capture = false;
  PhaseResult out;
  out.name = name;
  out.wall_s = std::chrono::duration<double>(b.t - a.t).count();
  out.mean_wakeups_per_s = double(b.wakeups - a.wakeups) / out.wall_s;
  std::sort(window_rates.begin(), window_rates.end());
  out.wakeups_per_s = window_rates.empty() ? out.mean_wakeups_per_s : window_rates[window_rates.size() / 2];
  out.interrupt_per_s = double(b.interrupt - a.interrupt) / out.wall_s;
  out.pkg_idle_per_s = double(b.pkg_idle - a.pkg_idle) / out.wall_s;
  out.process_cpu_pct = double(b.cpu_ns - a.cpu_ns) / 1e9 / out.wall_s * 100.0;
  out.blocks = r.blocks.load() - b0;
  out.late = r.late.load() - l0;
  for (const auto& [tid, after] : b.threads) {
    const auto before = a.threads.find(tid);
    const uint64_t base = before == a.threads.end() ? 0 : before->second.cpu_ns;
    out.threads.push_back({tid, {after.name, double(after.cpu_ns - base) / 1e9 / out.wall_s * 100.0}});
  }
  std::sort(out.threads.begin(), out.threads.end(),
            [](const auto& x, const auto& y) { return x.second.second > y.second.second; });
  std::lock_guard<std::mutex> lock(r.capture_mutex);
  double sumsq = 0;
  for (float v : r.captured) {
    if (!std::isfinite(v)) { ++out.nonfinite; continue; }
    out.peak = std::max(out.peak, double(std::abs(v)));
    sumsq += double(v) * v;
  }
  if (!r.captured.empty()) out.rms = std::sqrt(sumsq / r.captured.size());
  // A dropout: a whole block of silence inside a phase that otherwise sounds.
  if (out.peak > 1e-3)
    for (std::size_t start = 0; start + kFrames <= r.captured.size(); start += kFrames) {
      float block_peak = 0;
      for (std::size_t i = start; i < start + kFrames; ++i) block_peak = std::max(block_peak, std::abs(r.captured[i]));
      out.silent_blocks += block_peak < 1e-6f;
    }
  if (out.peak > 1e-4) out.hz = dominant_hz(r.captured);
  auto times = r.render_us;
  std::sort(times.begin(), times.end());
  if (!times.empty()) {
    out.render_p50_us = times[times.size() / 2];
    out.render_p99_us = times[std::min(times.size() - 1, times.size() * 99 / 100)];
    out.render_max_us = times.back();
  }
  return out;
}

void print_phase(const PhaseResult& p, std::FILE* f) {
  std::fprintf(f, "PHASE %s wall_s=%.2f wakeups_per_s=%.1f mean_wakeups_per_s=%.1f interrupt_per_s=%.1f pkg_idle_per_s=%.1f "
                  "process_cpu_pct=%.2f blocks=%llu late=%llu silent_blocks=%llu rms=%.6f peak=%.6f hz=%.2f nonfinite=%llu render_p50_us=%.1f render_p99_us=%.1f render_max_us=%.1f\n",
               p.name.c_str(), p.wall_s, p.wakeups_per_s, p.mean_wakeups_per_s, p.interrupt_per_s, p.pkg_idle_per_s,
               p.process_cpu_pct, (unsigned long long)p.blocks, (unsigned long long)p.late,
               (unsigned long long)p.silent_blocks, p.rms, p.peak, p.hz,
               (unsigned long long)p.nonfinite, p.render_p50_us, p.render_p99_us, p.render_max_us);
  for (const auto& [tid, info] : p.threads)
    if (info.second >= 0.05)
      std::fprintf(f, "  THREAD %s tid=%llu name=\"%s\" cpu_pct=%.2f\n", p.name.c_str(),
                   (unsigned long long)tid, info.first.c_str(), info.second);
}

void write_json(const std::string& path, const std::vector<PhaseResult>& phases, double load1) {
  std::ofstream out(path);
  out << "{\n  \"load_average_1m\": " << load1 << ",\n  \"phases\": [\n";
  for (std::size_t i = 0; i < phases.size(); ++i) {
    const auto& p = phases[i];
    out << "    {\"name\": \"" << p.name << "\", \"wall_s\": " << p.wall_s
        << ", \"wakeups_per_s\": " << p.wakeups_per_s << ", \"interrupt_wakeups_per_s\": " << p.interrupt_per_s
        << ", \"pkg_idle_wakeups_per_s\": " << p.pkg_idle_per_s << ", \"process_cpu_pct\": " << p.process_cpu_pct
        << ", \"blocks\": " << p.blocks << ", \"late_blocks\": " << p.late
        << ", \"silent_blocks\": " << p.silent_blocks << ", \"rms\": " << p.rms
        << ", \"peak\": " << p.peak << ", \"hz\": " << p.hz << ", \"nonfinite\": " << p.nonfinite
        << ", \"render_p50_us\": " << p.render_p50_us << ", \"render_p99_us\": " << p.render_p99_us
        << ", \"render_max_us\": " << p.render_max_us << ", \"threads\": [";
    for (std::size_t t = 0; t < p.threads.size(); ++t)
      out << (t ? ", " : "") << "{\"tid\": " << p.threads[t].first << ", \"name\": \""
          << json_escape(p.threads[t].second.first) << "\", \"cpu_pct\": " << p.threads[t].second.second << "}";
    out << "]}" << (i + 1 < phases.size() ? "," : "") << "\n";
  }
  out << "  ]\n}\n";
}

OSType fourcc(const char* s) {
  if (!s || std::strlen(s) != 4) return 0;
  return (OSType(uint8_t(s[0])) << 24) | (OSType(uint8_t(s[1])) << 16) |
         (OSType(uint8_t(s[2])) << 8) | OSType(uint8_t(s[3]));
}

}  // namespace

int main(int argc, char** argv) {
  mach_timebase_info(&g_timebase);
  const char* executable = nullptr;
  const char* factory_name = "NativeNodalRmlProofAUFactory";
  const char* subtype = "Nnrl";
  const char* manufacturer = "PImp";
  const char* json_path = nullptr;
  double boot_s = 6, idle_s = 20, note_s = 10;
  int fast_pull_blocks = 0;
  const char* wav_path = nullptr;  // --wav: the fast-pull render, stereo float
  const char* note_wav = nullptr;  // --note-wav: the real-time note phase, mono (L+R)/2, float
  const char* save_state = nullptr;  // --save-state: ClassInfo plist after the render
  const char* load_state = nullptr;  // --load-state: ClassInfo plist applied before it
  std::vector<int> extra_note_ons;              // --note-on-at BLOCK (C4, fast-pull mode)
  std::vector<int> note_offs;                   // --note-off-at BLOCK (C4)
  std::vector<int> all_notes_off_at;            // --all-notes-off-at BLOCK: CC 123 on 16 channels
  std::vector<std::array<int, 3>> ccs;          // --cc-at BLOCK:CC:VALUE (channel 1, from the host)
  std::vector<std::pair<int, int>> pauses;      // --pause-at BLOCK:MS (wall-clock wait in the pull loop)
  std::vector<std::pair<int, int>> rms_windows;  // --rms-window FIRST:LAST (blocks)
  UInt32 host_frames = 0;    // --host-frames N: render each 512-frame block as 512/N calls
  bool paced = false;        // --paced: pull at real time instead of as fast as possible
  int first_note_block = 40; // --first-note-block N: the measured note-on
  int load_threads = 0;
  long max_silent = -1;      // dropped blocks are reported; gated only when asked
  long compare_poll_us = 0;  // same-run poll-off vs poll-on control
  double min_ratio = 20;
  bool rt_render = false;
  bool host_workgroup = false;  // publish a real workgroup if the AU observes one
  double max_idle = -1, max_note = -1, max_stopped = -1;
  double stopped_s = 0;
  bool allow_no_rom = false;
  bool expect_over_bound = false;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    auto next = [&](const char* fallback) { return i + 1 < argc ? argv[++i] : fallback; };
    if (arg == "--executable") executable = next(nullptr);
    else if (arg == "--factory") factory_name = next(factory_name);
    else if (arg == "--subtype") subtype = next(subtype);
    else if (arg == "--manufacturer") manufacturer = next(manufacturer);
    else if (arg == "--json") json_path = next(nullptr);
    else if (arg == "--boot-s") boot_s = std::atof(next("6"));
    else if (arg == "--idle-s") idle_s = std::atof(next("20"));
    else if (arg == "--note-s") note_s = std::atof(next("10"));
    else if (arg == "--max-idle-wakeups") max_idle = std::atof(next("-1"));
    else if (arg == "--max-note-wakeups") max_note = std::atof(next("-1"));
    else if (arg == "--stopped-s") stopped_s = std::atof(next("0"));
    else if (arg == "--max-stopped-wakeups") max_stopped = std::atof(next("-1"));
    else if (arg == "--allow-no-rom") allow_no_rom = true;
    else if (arg == "--fast-pull-blocks") fast_pull_blocks = std::atoi(next("0"));
    else if (arg == "--wav") wav_path = next(nullptr);
    else if (arg == "--note-wav") note_wav = next(nullptr);
    else if (arg == "--save-state") save_state = next(nullptr);
    else if (arg == "--load-state") load_state = next(nullptr);
    else if (arg == "--note-on-at") extra_note_ons.push_back(std::atoi(next("0")));
    else if (arg == "--note-off-at") note_offs.push_back(std::atoi(next("0")));
    else if (arg == "--all-notes-off-at") all_notes_off_at.push_back(std::atoi(next("0")));
    else if (arg == "--cc-at") {
      int b = 0, c = 0, v = 0;
      if (std::sscanf(next("0:0:0"), "%d:%d:%d", &b, &c, &v) == 3) ccs.push_back({b, c, v});
    }
    else if (arg == "--pause-at") {
      const std::string w = next("0:0");
      const auto colon = w.find(':');
      pauses.push_back({std::atoi(w.substr(0, colon).c_str()),
                        std::atoi(w.substr(colon == std::string::npos ? 0 : colon + 1).c_str())});
    }
    else if (arg == "--host-frames") host_frames = UInt32(std::atoi(next("0")));
    else if (arg == "--paced") paced = true;
    else if (arg == "--first-note-block") first_note_block = std::atoi(next("40"));
    else if (arg == "--rms-window") {
      const std::string w = next("0:0");
      const auto colon = w.find(':');
      rms_windows.push_back({std::atoi(w.substr(0, colon).c_str()),
                             std::atoi(w.substr(colon == std::string::npos ? 0 : colon + 1).c_str())});
    }
    else if (arg == "--rate") kRate = std::atof(next("44100"));
    else if (arg == "--load-threads") load_threads = std::atoi(next("0"));
    else if (arg == "--max-silent-blocks") max_silent = std::atol(next("-1"));
    else if (arg == "--compare-poll-us") compare_poll_us = std::atol(next("0"));
    else if (arg == "--min-ratio") min_ratio = std::atof(next("20"));
    else if (arg == "--rt-render") rt_render = true;
    else if (arg == "--host-workgroup") host_workgroup = true;
    else if (arg == "--expect-over-bound") expect_over_bound = true;
    else { std::fprintf(stderr, "unknown argument %s\n", arg.c_str()); return 2; }
  }
  const char* rom = std::getenv("PULP_NODAL_ROM");
  if (!allow_no_rom && (!rom || !*rom)) {
    std::printf("SKIP PULP_NODAL_ROM is not set\n");
    return 77;
  }
  double load[3]{};
  getloadavg(load, 3);

  AudioComponentDescription desc{kAudioUnitType_MusicDevice, fourcc(subtype), fourcc(manufacturer), 0, 0};
  AudioComponent component = nullptr;
  if (executable) {
    void* handle = dlopen(executable, RTLD_NOW | RTLD_LOCAL);
    if (!handle) { std::fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 3; }
    auto factory = reinterpret_cast<AudioComponentFactoryFunction>(dlsym(handle, factory_name));
    Dl_info info{};
    if (!factory || !dladdr(reinterpret_cast<const void*>(factory), &info) || !info.dli_fname ||
        std::strcmp(info.dli_fname, executable) != 0) {
      std::fprintf(stderr, "factory %s missing or not from the given executable\n", factory_name);
      return 3;
    }
    component = AudioComponentRegister(&desc, CFSTR("Idle wakeup probe"), 0, factory);
  } else {
    component = AudioComponentFindNext(nullptr, &desc);
  }
  if (compare_poll_us > 0) {
    // Control for the idle-wakeup gate, robust to host load: measure the
    // same build twice in one process, first sleeping (hook unset) and then
    // with the worker forced to poll every compare_poll_us through the test
    // hook (read when the AU initializes). Pass only when the polling
    // instance wakes at least min_ratio times as often as the sleeping one
    // and exceeds the absolute idle bound the main test enforces. A build
    // without test hooks cannot poll, so the ratio stays ~1 and this fails.
    auto measure = [&](bool poll) -> double {
      if (poll) setenv("PULP_NODAL_WORKER_IDLE_POLL_US", std::to_string(compare_poll_us).c_str(), 1);
      else unsetenv("PULP_NODAL_WORKER_IDLE_POLL_US");
      AudioUnit instance = nullptr;
      if (!component || AudioComponentInstanceNew(component, &instance) != noErr) return -1;
      UInt32 max_frames = kFrames;
      AudioStreamBasicDescription f{};
      f.mSampleRate = kRate;
      f.mFormatID = kAudioFormatLinearPCM;
      f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved;
      f.mBytesPerPacket = f.mBytesPerFrame = sizeof(float);
      f.mFramesPerPacket = 1;
      f.mChannelsPerFrame = 2;
      f.mBitsPerChannel = 32;
      if (AudioUnitSetProperty(instance, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0,
                               &max_frames, sizeof(max_frames)) != noErr ||
          AudioUnitSetProperty(instance, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &f,
                               sizeof(f)) != noErr ||
          AudioUnitInitialize(instance) != noErr) {
        AudioComponentInstanceDispose(instance);
        return -1;
      }
      unsetenv("PULP_NODAL_WORKER_IDLE_POLL_US");
      Renderer r;
      r.unit = instance;
      r.start();
      std::this_thread::sleep_for(std::chrono::duration<double>(boot_s));
      const auto phase = run_phase(r, poll ? "poll-on" : "poll-off", idle_s);
      r.join();
      AudioUnitUninitialize(instance);
      AudioComponentInstanceDispose(instance);
      print_phase(phase, stdout);
      return r.error.load() ? -1 : phase.wakeups_per_s;
    };
    const double off = measure(false);
    const double on = measure(true);
    const double ratio = off > 0 ? on / off : 0;
    const bool ok = off > 0 && on > 0 && ratio >= min_ratio && (max_idle < 0 || on > max_idle);
    std::printf("POLL_CONTROL off_median=%.1f on_median=%.1f ratio=%.1f min_ratio=%.1f bound=%.1f\n",
                off, on, ratio, min_ratio, max_idle);
    std::printf("RESULT %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
  }
  AudioUnit unit = nullptr;
  if (!component || AudioComponentInstanceNew(component, &unit) != noErr) {
    std::fprintf(stderr, "AU instance failed\n");
    return 3;
  }
  UInt32 frames = kFrames;
  AudioStreamBasicDescription fmt{};
  fmt.mSampleRate = kRate;
  fmt.mFormatID = kAudioFormatLinearPCM;
  fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved;
  fmt.mBytesPerPacket = fmt.mBytesPerFrame = sizeof(float);
  fmt.mFramesPerPacket = 1;
  fmt.mChannelsPerFrame = 2;
  fmt.mBitsPerChannel = 32;
  if (AudioUnitSetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0,
                           &frames, sizeof(frames)) != noErr ||
      AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &fmt,
                           sizeof(fmt)) != noErr ||
      AudioUnitInitialize(unit) != noErr) {
    std::fprintf(stderr, "AU initialize failed\n");
    return 3;
  }

  // kAudioUnitProperty_Latency change notifications (counted, with the
  // latency read inside the callback).
  static std::atomic<int> g_latency_notifications{0};
  static std::atomic<double> g_latency_notified{0};
  AudioUnitAddPropertyListener(unit, kAudioUnitProperty_Latency,
      [](void*, AudioUnit au, AudioUnitPropertyID, AudioUnitScope scope, AudioUnitElement) {
        if (scope != kAudioUnitScope_Global) return;
        Float64 value = 0;
        UInt32 size = sizeof(value);
        if (AudioUnitGetProperty(au, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, &value, &size) == noErr)
          g_latency_notified = value;
        g_latency_notifications++;
      }, nullptr);
  if (fast_pull_blocks > 0) {
    std::this_thread::sleep_for(std::chrono::duration<double>(boot_s));
    Float64 latency_before_s = 0;
    {
      UInt32 size = sizeof(latency_before_s);
      AudioUnitGetProperty(unit, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, &latency_before_s, &size);
    }
    if (load_state) {
      std::ifstream input(load_state, std::ios::binary);
      std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
      CFDataRef data = CFDataCreate(nullptr, bytes.data(), CFIndex(bytes.size()));
      CFPropertyListRef plist = data ? CFPropertyListCreateWithData(nullptr, data, 0, nullptr, nullptr) : nullptr;
      const OSStatus status = plist ? AudioUnitSetProperty(unit, kAudioUnitProperty_ClassInfo,
                                                           kAudioUnitScope_Global, 0, &plist, sizeof(plist))
                                    : -1;
      if (plist) CFRelease(plist);
      if (data) CFRelease(data);
      if (status != noErr) { std::printf("FAIL load state %d\n", int(status)); return 1; }
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    float left[kFrames], right[kFrames];
    struct { UInt32 count; AudioBuffer buffers[2]; } list{};
    std::vector<float> note;
    std::vector<float> stereo;  // interleaved, every block
    unsigned silent = 0;
    const auto start = Clock::now();
    const UInt32 call_frames = host_frames > 0 && host_frames <= kFrames && kFrames % host_frames == 0
                                   ? host_frames
                                   : kFrames;
    for (int block = 0; block < fast_pull_blocks; ++block) {
      if (block == first_note_block) MusicDeviceMIDIEvent(unit, 0x90, 60, 100, 0);
      for (const int at : extra_note_ons)
        if (block == at) MusicDeviceMIDIEvent(unit, 0x90, 60, 100, 0);
      for (const int at : note_offs)
        if (block == at) MusicDeviceMIDIEvent(unit, 0x80, 60, 0, 0);
      for (const auto& cc : ccs)
        if (block == cc[0]) MusicDeviceMIDIEvent(unit, 0xB0, UInt32(cc[1]), UInt32(cc[2]), 0);
      for (const int at : all_notes_off_at)
        if (block == at)
          for (UInt32 channel = 0; channel < 16; ++channel) MusicDeviceMIDIEvent(unit, 0xB0 | channel, 123, 0, 0);
      for (const auto& [at, ms] : pauses)
        if (block == at) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
      std::fill_n(left, kFrames, 0.0f);
      std::fill_n(right, kFrames, 0.0f);
      list.count = 2;
      list.buffers[0] = {1, sizeof(left), left};
      list.buffers[1] = {1, sizeof(right), right};
      // The block in calls of call_frames (the host's callback size), each
      // writing its own slice; --paced holds each call to real time.
      for (UInt32 offset = 0; offset < kFrames; offset += call_frames) {
        list.count = 2;
        list.buffers[0] = {1, UInt32(call_frames * sizeof(float)), left + offset};
        list.buffers[1] = {1, UInt32(call_frames * sizeof(float)), right + offset};
        AudioTimeStamp ts{};
        ts.mFlags = kAudioTimeStampSampleTimeValid;
        ts.mSampleTime = double(block) * kFrames + offset;
        AudioUnitRenderActionFlags flags = 0;
        if (AudioUnitRender(unit, &flags, &ts, 0, call_frames, reinterpret_cast<AudioBufferList*>(&list)) != noErr) {
          std::printf("FAIL render error\n");
          return 1;
        }
        if (paced)
          std::this_thread::sleep_until(start + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(
                                                    (double(block) * kFrames + offset + call_frames) / kRate)));
      }
      for (UInt32 i = 0; i < kFrames; ++i) {
        stereo.push_back(left[i]);
        stereo.push_back(right[i]);
      }
      if (block >= first_note_block + 10) {
        float block_peak = 0;
        for (UInt32 i = 0; i < kFrames; ++i) {
          note.push_back(0.5f * (left[i] + right[i]));
          block_peak = std::max({block_peak, std::abs(left[i]), std::abs(right[i])});
        }
        silent += block_peak < 1e-6f;
      }
    }
    const double wall = std::chrono::duration<double>(Clock::now() - start).count();
    double peak = 0, sumsq = 0;
    for (float v : note) { peak = std::max(peak, double(std::abs(v))); sumsq += double(v) * v; }
    const double rms = note.empty() ? 0 : std::sqrt(sumsq / note.size());
    const double hz = peak > 1e-4 ? dominant_hz(note) : 0;
    const double rtf = (double(fast_pull_blocks) * kFrames / kRate) / wall;
    const double c4 = 261.6256;
    const bool ok = silent == 0 && peak > 1e-3 && std::abs(hz - c4) < c4 * 0.03;
    if (wav_path) {
      // 32-bit float WAVE, stereo, interleaved.
      std::ofstream wav(wav_path, std::ios::binary);
      const uint32_t data_bytes = uint32_t(stereo.size() * sizeof(float));
      const auto u32 = [&](uint32_t v) { wav.write(reinterpret_cast<const char*>(&v), 4); };
      const auto u16 = [&](uint16_t v) { wav.write(reinterpret_cast<const char*>(&v), 2); };
      wav.write("RIFF", 4); u32(36 + data_bytes); wav.write("WAVE", 4);
      wav.write("fmt ", 4); u32(16); u16(3); u16(2); u32(uint32_t(kRate));
      u32(uint32_t(kRate) * 8); u16(8); u16(32);
      wav.write("data", 4); u32(data_bytes);
      wav.write(reinterpret_cast<const char*>(stereo.data()), data_bytes);
    }
    // High-frequency content: energy of the fourth difference of the held
    // note relative to the note itself. Tracks the resampler's top-band
    // response (Mame HQ vs Lofi differ by ~4 dB), not a calibrated band.
    double hf4 = 0;
    {
      std::vector<double> d(note.begin(), note.end());
      for (int k = 0; k < 4 && d.size() > 1; ++k) {
        for (std::size_t i = 0; i + 1 < d.size(); ++i) d[i] = d[i + 1] - d[i];
        d.pop_back();
      }
      double e = 0;
      for (double v : d) e += v * v;
      const double e_note = sumsq;
      hf4 = (e > 0 && e_note > 0) ? 10 * std::log10((e / d.size()) / (e_note / note.size())) : -300;
    }
    if (save_state) {
      CFPropertyListRef plist = nullptr;
      UInt32 size = sizeof(plist);
      if (AudioUnitGetProperty(unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &plist,
                               &size) == noErr && plist) {
        CFDataRef data = CFPropertyListCreateData(nullptr, plist, kCFPropertyListBinaryFormat_v1_0, 0, nullptr);
        if (data) {
          std::ofstream out(save_state, std::ios::binary);
          out.write(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), CFDataGetLength(data));
          CFRelease(data);
        }
        CFRelease(plist);
      } else {
        std::printf("FAIL save state\n");
        return 1;
      }
    }
    // Reported latency (kAudioUnitProperty_Latency, seconds) and the measured
    // delay from the note-on (start of block 40) to the first sample above
    // -60 dBFS. The onset includes the patch's attack, so compare onsets
    // between latency settings or against another plug-in, never alone.
    Float64 latency_s = 0;
    UInt32 latency_size = sizeof(latency_s);
    AudioUnitGetProperty(unit, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, &latency_s, &latency_size);
    long onset = -1;
    const std::size_t note_on = std::size_t(first_note_block) * kFrames;
    for (std::size_t i = note_on; 2 * i + 1 < stereo.size(); ++i)
      if (std::abs(stereo[2 * i]) > 1e-3f || std::abs(stereo[2 * i + 1]) > 1e-3f) { onset = long(i - note_on); break; }
    std::printf("FAST_PULL blocks=%d rtf=%.2f note_blocks=%d silent_blocks=%u peak=%.6f rms=%.6f hz=%.2f hf4_db=%.3f "
                "latency_samples=%.1f onset_samples=%ld\n",
                fast_pull_blocks, rtf, std::max(0, fast_pull_blocks - first_note_block - 10), silent, peak, rms, hz, hf4,
                latency_s * kRate, onset);
    for (const auto& [first, last] : rms_windows) {
      double e = 0;
      std::size_t n = 0;
      for (int b = first; b <= last && b < fast_pull_blocks; ++b)
        for (UInt32 i = 0; i < kFrames; ++i) {
          const std::size_t k = (std::size_t(b) * kFrames + i) * 2;
          e += double(stereo[k]) * stereo[k] + double(stereo[k + 1]) * stereo[k + 1];
          n += 2;
        }
      std::printf("WINDOW %d:%d rms=%.6f\n", first, last, n ? std::sqrt(e / n) : 0.0);
    }
    // Let a main-thread notification land.
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.3, false);
    std::printf("LATENCY before_load_samples=%.1f after_samples=%.1f notifications=%d notified_samples=%.1f\n",
                latency_before_s * kRate, latency_s * kRate, g_latency_notifications.load(),
                g_latency_notified.load() * kRate);
    AudioUnitUninitialize(unit);
    AudioComponentInstanceDispose(unit);
    std::printf("RESULT %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
  }

  // Synthetic contention: default-QoS threads that spin for the whole run.
  std::atomic<bool> stop_load{false};
  std::vector<std::thread> load_workers;
  for (int i = 0; i < load_threads; ++i)
    load_workers.emplace_back([&stop_load] {
      pthread_setname_np("probe-load");
      volatile uint64_t x = 0;
      while (!stop_load.load(std::memory_order_relaxed)) x = x + 1;
    });
  struct LoadJoin {
    std::atomic<bool>& stop; std::vector<std::thread>& threads;
    ~LoadJoin() { stop = true; for (auto& t : threads) t.join(); }
  } load_join{stop_load, load_workers};
  if (load_threads) std::printf("LOAD_THREADS %d\n", load_threads);

  // A host that renders inside an audio workgroup tells the plug-in through
  // kAudioUnitProperty_RenderContextObserver. With --host-workgroup the probe
  // creates a real CoreAudio work interval and publishes it the way the OS
  // does, so a plug-in whose auxiliary threads join it is measured joined.
  os_workgroup_t interval = nullptr;
  AURenderContextObserver observer = nil;
  if (host_workgroup) {
    UInt32 size = sizeof(observer);
    const OSStatus status = AudioUnitGetProperty(unit, kAudioUnitProperty_RenderContextObserver,
                                                 kAudioUnitScope_Global, 0, &observer, &size);
    if (status != noErr || !observer) {
      observer = nil;
      std::printf("HOST_WORKGROUP observer=absent status=%d\n", int(status));
    } else if (__builtin_available(macOS 12.0, *)) {
      interval = AudioWorkIntervalCreate("probe-render", OS_CLOCK_MACH_ABSOLUTE_TIME, nullptr);
      AudioUnitRenderContext context{};
      context.workgroup = interval;
      const auto t0 = Clock::now();
      observer(&context);
      std::printf("HOST_WORKGROUP observer=present published=%d barrier_us=%.1f\n",
                  interval != nullptr,
                  std::chrono::duration<double, std::micro>(Clock::now() - t0).count());
    }
  }

  Renderer renderer;
  renderer.unit = unit;
  renderer.realtime = rt_render;
  renderer.start();
  std::this_thread::sleep_for(std::chrono::duration<double>(boot_s));

  std::vector<PhaseResult> phases;
  if (idle_s > 0) phases.push_back(run_phase(renderer, "idle", idle_s));
  if (note_s > 0) {
    MusicDeviceMIDIEvent(unit, 0x90, 60, 100, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));  // attack settles before measuring
    phases.push_back(run_phase(renderer, "note", note_s));
    if (note_wav) {
      std::lock_guard<std::mutex> lock(renderer.capture_mutex);
      std::ofstream wav(note_wav, std::ios::binary);
      const uint32_t data_bytes = uint32_t(renderer.captured.size() * sizeof(float));
      const auto u32 = [&](uint32_t v) { wav.write(reinterpret_cast<const char*>(&v), 4); };
      const auto u16 = [&](uint16_t v) { wav.write(reinterpret_cast<const char*>(&v), 2); };
      wav.write("RIFF", 4); u32(36 + data_bytes); wav.write("WAVE", 4);
      wav.write("fmt ", 4); u32(16); u16(3); u16(1); u32(uint32_t(kRate));
      u32(uint32_t(kRate) * 4); u16(4); u16(32);
      wav.write("data", 4); u32(data_bytes);
      wav.write(reinterpret_cast<const char*>(renderer.captured.data()), data_bytes);
    }
    MusicDeviceMIDIEvent(unit, 0x80, 60, 0, 0);
  }
  renderer.join();
  if (observer && interval) observer(nullptr);  // the host's explicit removal
  if (stopped_s > 0) {
    // Host transport stopped: instance alive, no render calls at all.
    std::this_thread::sleep_for(std::chrono::seconds(1));
    phases.push_back(run_phase(renderer, "stopped", stopped_s));
  }
  const int render_error = renderer.error.load();
  AudioUnitUninitialize(unit);
  AudioComponentInstanceDispose(unit);
  if (interval) os_release(interval);

  std::printf("LOAD load_average_1m=%.2f 5m=%.2f 15m=%.2f\n", load[0], load[1], load[2]);
  for (const auto& p : phases) print_phase(p, stdout);
  if (json_path) write_json(json_path, phases, load[0]);

  bool ok = render_error == 0;
  bool over_bound = false;
  if (!ok) std::printf("FAIL render error %d\n", render_error);
  for (const auto& p : phases) {
    const double bound = p.name == "idle" ? max_idle : p.name == "note" ? max_note : max_stopped;
    if (bound >= 0 && p.wakeups_per_s > bound) {
      std::printf("%s %s wakeups_per_s=%.1f exceeds bound %.1f\n", expect_over_bound ? "OVER" : "FAIL",
                  p.name.c_str(), p.wakeups_per_s, bound);
      over_bound = true;
    }
    if (p.nonfinite) { std::printf("FAIL %s nonfinite samples\n", p.name.c_str()); ok = false; }
    if (max_silent >= 0 && p.silent_blocks > uint64_t(max_silent)) {
      std::printf("FAIL %s dropped %llu blocks\n", p.name.c_str(), (unsigned long long)p.silent_blocks);
      ok = false;
    }
    if (p.name == "note" && executable && p.peak <= 1e-5) {
      std::printf("FAIL held note rendered silence\n");
      ok = false;
    }
  }
  // A control run (--expect-over-bound) passes only when the audio was right
  // AND some phase exceeded its bound: proof the bound can fail.
  if (expect_over_bound) {
    if (!over_bound) std::printf("FAIL control stayed within every bound\n");
    ok = ok && over_bound;
  } else {
    ok = ok && !over_bound;
  }
  std::printf("RESULT %s\n", ok ? "PASS" : "FAIL");
  return ok ? 0 : 1;
}
