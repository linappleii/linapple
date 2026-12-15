// SPDX-License-Identifier: GPL-2.0-only
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <future>
#include <initializer_list>
#include <ios>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "Peripheral_Types.h"
#include "apple2/CPU.h"
#include "apple2/Memory.h"
#include "doctest.h"
#include "linapple/LinAppleCore.h"
#include "linapple/LinAppleCore_Config.h"
#include "linapple/LinAppleCore_Debug.h"
#include "linapple/LinAppleCore_Peripheral.h"
#include "linapple/LinAppleCore_Types.h"
#include "linapple/LinAppleCore_Video.h"
#include "test_fixtures.h"
#include "test_fixtures_core.h"
#include "test_frontend_abi_c.h"
#include "util/Util_Crc32.h"

namespace {

struct FrontendAbiStateGuard {
  LinappleMachineType saved_machine;
  LinappleLanguage saved_language;
  AppMode saved_mode;
  LinappleTimeSourceConfig saved_time_source{};
  LinappleVideoMode saved_video_mode;
  LinappleVideoStandard saved_video_standard;
  uint32_t saved_mono_rgb;
  bool saved_budget_mode;
  bool saved_show_leds;
  bool saved_frame_ready;
  bool saved_debug_enabled;

  FrontendAbiStateGuard()
      : saved_machine(frontend_abi_c_get_machine()),
        saved_language(frontend_abi_c_get_language()),
        saved_mode(frontend_abi_c_get_mode()),
        saved_video_mode(frontend_abi_c_video_get_mode()),
        saved_video_standard(frontend_abi_c_video_get_standard()),
        saved_mono_rgb(frontend_abi_c_video_get_monochrome_rgb()),
        saved_budget_mode(frontend_abi_c_video_get_budget_mode()),
        saved_show_leds(frontend_abi_c_video_get_show_leds()),
        saved_frame_ready(frontend_abi_c_video_is_frame_ready()),
        saved_debug_enabled(frontend_abi_c_debug_is_enabled()) {
    frontend_abi_c_time_get_source(&saved_time_source);
  }

  FrontendAbiStateGuard(const FrontendAbiStateGuard&) = delete;
  auto operator=(const FrontendAbiStateGuard&)
      -> FrontendAbiStateGuard& = delete;
  FrontendAbiStateGuard(FrontendAbiStateGuard&&) = delete;
  auto operator=(FrontendAbiStateGuard&&) -> FrontendAbiStateGuard& = delete;

  ~FrontendAbiStateGuard() {
    frontend_abi_c_clear_callbacks();
    frontend_abi_c_set_custom_rom(nullptr, 0);
    frontend_abi_c_set_machine(static_cast<int>(saved_machine));
    frontend_abi_c_set_language(static_cast<int>(saved_language));
    frontend_abi_c_set_mode(static_cast<int>(saved_mode));
    frontend_abi_c_time_set_source(&saved_time_source);
    frontend_abi_c_video_set_mode(static_cast<int>(saved_video_mode));
    frontend_abi_c_video_set_standard(static_cast<int>(saved_video_standard));
    frontend_abi_c_video_set_monochrome_rgb(saved_mono_rgb);
    frontend_abi_c_video_set_budget_mode(saved_budget_mode);
    frontend_abi_c_video_set_show_leds(saved_show_leds);
    frontend_abi_c_video_set_frame_ready(saved_frame_ready);
    frontend_abi_c_debug_set_enabled(saved_debug_enabled);
  }
};

struct FrameContender {
  LinappleStatus acquire_status;
  LinappleStatus release_status;
  int acquired_stamp;
};

struct FrameContention {
  std::future<void> started;
  std::future<FrameContender> result;
};

using FrameAcquire = LinappleStatus (*)(LinappleFrameView*);
using FrameRelease = LinappleStatus (*)();

auto acquire_release_on_thread(FrameAcquire acquire, FrameRelease release,
                               TestFixtures::OrderLog& log) -> FrameContention {
  auto started = std::make_shared<std::promise<void>>();
  FrameContention contention;
  contention.started = started->get_future();
  contention.result =
      std::async(std::launch::async, [acquire, release, started, &log] {
        LinappleFrameView view{};
        started->set_value();
        const LinappleStatus acquire_status = acquire(&view);
        const int acquired_stamp = log.stamp();
        const LinappleStatus release_status = release();
        return FrameContender{acquire_status, release_status, acquired_stamp};
      });
  return contention;
}

auto contend_for_video_frame(TestFixtures::OrderLog& log) -> FrameContention {
  return acquire_release_on_thread(frontend_abi_c_video_acquire_frame,
                                   frontend_abi_c_video_release_frame, log);
}

}  // namespace

// S2: an enum parameter lets a C caller pass a value outside the enum, which
// is undefined behaviour once the core loads it, so these take int32_t.
static_assert(std::is_same<decltype(&linapple_set_mode),
                           LinappleStatus (*)(int32_t)>::value,
              "linapple_set_mode takes int32_t");
static_assert(std::is_same<decltype(&linapple_video_set_mode),
                           LinappleStatus (*)(int32_t)>::value,
              "linapple_video_set_mode takes int32_t");
static_assert(std::is_same<decltype(&linapple_video_set_standard),
                           LinappleStatus (*)(int32_t)>::value,
              "linapple_video_set_standard takes int32_t");
static_assert(std::is_same<decltype(&linapple_set_machine_type),
                           LinappleStatus (*)(int32_t)>::value,
              "linapple_set_machine_type takes int32_t");
static_assert(std::is_same<decltype(&linapple_set_keyboard_language),
                           LinappleStatus (*)(int32_t)>::value,
              "linapple_set_keyboard_language takes int32_t");

TEST_CASE("Frontend C99 ABI version matches header constant") {
  CHECK(frontend_abi_c_runtime_version() == frontend_abi_c_header_version());
  CHECK(frontend_abi_c_runtime_version() == 1);
}

TEST_CASE("Frontend C99 ABI rejects invalid callback descriptors") {
  const FrontendAbiStateGuard guard;

  CHECK(frontend_abi_c_register_bad_version() == linapple_err_abi_mismatch);
  CHECK(frontend_abi_c_register_size_zero() == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_register_size_too_small() ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_register_size_too_large() ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_register_unknown_cap() == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_register_title_cap_without_cb() ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_register_title_cb_without_cap() ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_register_audio_cap_missing_one_cb() ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_register_audio_cb_without_cap() ==
        linapple_err_invalid_argument);
}

TEST_CASE(
    "Frontend C99 ABI callback dispatch, failed-register preservation, and "
    "clearing") {
  const FrontendAbiStateGuard guard;
  FrontendAbiTitleCapture capture{};

  CHECK(frontend_abi_c_register_title_cb(&capture) == linapple_ok);
  frontend_abi_c_trigger_title("LinApple C99");
  CHECK(capture.call_count == 1);
  CHECK(std::string(capture.last_title) == "LinApple C99");

  // NULL title is a safe no-op.
  frontend_abi_c_trigger_title(nullptr);
  CHECK(capture.call_count == 1);

  // Failed registrations must not clobber the active callback.
  CHECK(frontend_abi_c_register_bad_version() == linapple_err_abi_mismatch);
  CHECK(frontend_abi_c_register_size_too_small() ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_register_title_cap_without_cb() ==
        linapple_err_invalid_argument);
  frontend_abi_c_trigger_title("Still Active");
  CHECK(capture.call_count == 2);
  CHECK(std::string(capture.last_title) == "Still Active");

  // Empty valid descriptor clears prior callbacks.
  CHECK(frontend_abi_c_register_empty_descriptor() == linapple_ok);
  frontend_abi_c_trigger_title("Ignored After Empty");
  CHECK(capture.call_count == 2);

  // Re-register and clear via NULL.
  CHECK(frontend_abi_c_register_title_cb(&capture) == linapple_ok);
  CHECK(frontend_abi_c_clear_callbacks() == linapple_ok);
  frontend_abi_c_trigger_title("Ignored After Null");
  CHECK(capture.call_count == 2);
}

TEST_CASE("S2: an older descriptor is read only up to its size") {
  const FrontendAbiStateGuard guard;
  FrontendAbiTitleCapture capture{};

  CHECK(frontend_abi_c_register_sized_title_cb(
            offsetof(LinappleFrontendCallbacks, on_log),
            linapple_frontend_cap_title, &capture) == linapple_ok);
  frontend_abi_c_trigger_title("Older Header");
  CHECK(capture.call_count == 1);
  CHECK(std::string(capture.last_title) == "Older Header");
}

TEST_CASE("S2: a header-only descriptor is accepted") {
  const FrontendAbiStateGuard guard;
  CHECK(frontend_abi_c_register_sized_title_cb(
            offsetof(LinappleFrontendCallbacks, on_video_frame),
            linapple_frontend_cap_none, nullptr) == linapple_ok);
}

TEST_CASE("S2: a capability whose callback lies past struct_size is refused") {
  const FrontendAbiStateGuard guard;
  FrontendAbiTitleCapture capture{};
  CHECK(frontend_abi_c_register_sized_title_cb(
            offsetof(LinappleFrontendCallbacks, on_title_changed),
            linapple_frontend_cap_title,
            &capture) == linapple_err_invalid_argument);
}

TEST_CASE("S2: a descriptor size off a member boundary is refused") {
  const FrontendAbiStateGuard guard;
  CHECK(frontend_abi_c_register_sized_title_cb(
            offsetof(LinappleFrontendCallbacks, on_video_frame) - 1,
            linapple_frontend_cap_none,
            nullptr) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_register_sized_title_cb(
            offsetof(LinappleFrontendCallbacks, on_audio_channels) + 1,
            linapple_frontend_cap_none,
            nullptr) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_register_sized_title_cb(
            sizeof(LinappleFrontendCallbacks) - 1, linapple_frontend_cap_none,
            nullptr) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_register_sized_title_cb(
            sizeof(LinappleFrontendCallbacks) + 1, linapple_frontend_cap_none,
            nullptr) == linapple_err_invalid_argument);
}

TEST_CASE("S2: on_log receives the core's log lines") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTempDir dir;
  const std::string missing = dir.path() + "/missing.aws";
  FrontendAbiLogCapture capture{};

  REQUIRE(frontend_abi_c_register_log_cb(&capture) == linapple_ok);
  CHECK(frontend_abi_c_snapshot_load_file(missing.c_str()) ==
        linapple_err_not_found);
  CHECK(capture.call_count == 1);
  CHECK(capture.last_level == linapple_log_error);
  CHECK(std::string(capture.last_message).find(missing) != std::string::npos);
}

#ifdef ENABLE_PERIPHERAL_SPEAKER
namespace {
struct AudioEntry {
  void* ctx;
  int stamp;
};

// The first audio callback holds the emulation thread inside the frontend
// until the test opens the latch, so a clear racing it has something to wait
// for.
struct AudioGate {
  TestFixtures::OrderLog log;
  std::mutex mutex;
  std::vector<AudioEntry> entries;
  std::once_flag first_entry;
  std::promise<void> entered;
  std::promise<void> latch;
  std::shared_future<void> latch_opened{latch.get_future().share()};
};

struct AudioTap {
  AudioGate* gate;
};

auto gated_audio_channels(void* ctx, const char* peripheral_id, int slot,
                          const float* const* channels, size_t num_channels,
                          size_t num_samples) -> void {
  (void)peripheral_id;
  (void)slot;
  (void)channels;
  (void)num_channels;
  (void)num_samples;
  AudioGate& gate = *static_cast<AudioTap*>(ctx)->gate;
  {
    const std::lock_guard<std::mutex> lock(gate.mutex);
    gate.entries.push_back({ctx, gate.log.stamp()});
  }
  std::call_once(gate.first_entry, [&gate] {
    gate.entered.set_value();
    gate.latch_opened.wait();
  });
}

constexpr uint16_t speaker_toggle = 0xC030;

// A toggled cone keeps ringing for well over a frame, so the frame that
// follows pushes samples.
auto strobe_speaker() -> void { io_map_dispatch(0, speaker_toggle, 0, 0, 0); }

struct Registrar {
  LinappleStatus status;
  int return_stamp;
};

struct RegistrationRace {
  int latch_open_stamp;
  Registrar registrar;
};

// Holds the emulation thread inside the first audio callback, runs
// `registration` on another thread, and opens the latch once that thread is
// about to block.
template <typename Registration>
auto race_registration_against_audio(AudioGate& gate, Registration registration)
    -> RegistrationRace {
  strobe_speaker();
  std::future<void> emulation = std::async(std::launch::async, [] {
    linapple_run_frame(linapple_get_frame_cycles());
  });
  REQUIRE(gate.entered.get_future().wait_for(
              TestFixtures::contender_deadline) == std::future_status::ready);

  std::promise<void> started;
  const std::future<void> started_signal = started.get_future();
  std::future<Registrar> registrar =
      std::async(std::launch::async, [&gate, &started, registration] {
        started.set_value();
        const LinappleStatus status = registration();
        return Registrar{status, gate.log.stamp()};
      });
  REQUIRE(started_signal.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  std::this_thread::sleep_for(TestFixtures::settle_window);
  const int latch_open_stamp = gate.log.stamp();
  gate.latch.set_value();

  REQUIRE(registrar.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  const Registrar registrar_result = registrar.get();
  REQUIRE(emulation.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  emulation.get();

  strobe_speaker();
  linapple_run_frame(linapple_get_frame_cycles());
  return RegistrationRace{latch_open_stamp, registrar_result};
}

auto entries_after(AudioGate& gate, void* ctx, int stamp) -> std::ptrdiff_t {
  const std::lock_guard<std::mutex> lock(gate.mutex);
  return std::count_if(gate.entries.begin(), gate.entries.end(),
                       [ctx, stamp](const AudioEntry& entry) {
                         return entry.ctx == ctx && entry.stamp > stamp;
                       });
}
}  // namespace

TEST_CASE("S2: clearing the callbacks waits for an audio callback in flight") {
  const FrontendAbiStateGuard guard;
  AudioGate gate;
  AudioTap tap_a{&gate};
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  REQUIRE(frontend_abi_c_set_mode(app_mode_running) == linapple_ok);
  REQUIRE(frontend_abi_c_register_audio_cb(&tap_a, gated_audio_channels) ==
          linapple_ok);

  const RegistrationRace race = race_registration_against_audio(
      gate, [] { return frontend_abi_c_clear_callbacks(); });

  CHECK(race.registrar.status == linapple_ok);
  CHECK(race.registrar.return_stamp > race.latch_open_stamp);
  CHECK(entries_after(gate, &tap_a, race.registrar.return_stamp) == 0);
}

TEST_CASE("S2: replacing the callbacks waits for an audio callback in flight") {
  const FrontendAbiStateGuard guard;
  AudioGate gate;
  AudioTap tap_a{&gate};
  AudioTap tap_b{&gate};
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  REQUIRE(frontend_abi_c_set_mode(app_mode_running) == linapple_ok);
  REQUIRE(frontend_abi_c_register_audio_cb(&tap_a, gated_audio_channels) ==
          linapple_ok);

  const RegistrationRace race = race_registration_against_audio(gate, [&tap_b] {
    return frontend_abi_c_register_audio_cb(&tap_b, gated_audio_channels);
  });

  CHECK(race.registrar.status == linapple_ok);
  CHECK(race.registrar.return_stamp > race.latch_open_stamp);
  CHECK(entries_after(gate, &tap_a, race.registrar.return_stamp) == 0);
}
#endif

#if defined(ENABLE_PERIPHERAL_SPEAKER) || \
    defined(ENABLE_PERIPHERAL_MOCKINGBOARD)
namespace {
using AudioSourceEvent = std::pair<int, std::string>;

auto unregistered_sources(const FrontendAbiAudioSources& sources)
    -> std::vector<AudioSourceEvent> {
  const FrontendAbiAudioEventLog& log = sources.unregistered;
  const int kept = std::min<int>(log.count, frontend_abi_audio_event_capacity);
  std::vector<AudioSourceEvent> events;
  for (int i = 0; i < kept; ++i) {
    const FrontendAbiAudioEvent& event = log.events[i];
    events.emplace_back(event.slot,
                        event.has_id ? std::string(event.id) : "<null>");
  }
  std::sort(events.begin(), events.end());
  return events;
}

// The core stays up only inside, so the shutdown's unregistrations land in
// `sources` while it is still registered.
auto run_core_lifecycle(const TestFixtures::ScopedTestConfig& cfg,
                        FrontendAbiAudioSources& sources) -> void {
  REQUIRE(frontend_abi_c_register_audio_sources(&sources) == linapple_ok);
  const TestFixtures::ScopedCore core(cfg);
}
}  // namespace
#endif

#ifdef ENABLE_PERIPHERAL_SPEAKER
TEST_CASE("S2: shutdown unregisters the speaker by its id and nothing else") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  FrontendAbiAudioSources sources{};

  run_core_lifecycle(cfg, sources);

  const std::vector<AudioSourceEvent> expected = {{0, "linapple.speaker"}};
  CHECK(unregistered_sources(sources) == expected);
}
#endif

#ifdef ENABLE_PERIPHERAL_MOCKINGBOARD
TEST_CASE("S2: shutdown unregisters each audio card by its slot and id") {
  const FrontendAbiStateGuard guard;
  constexpr size_t slot_4 = 3;
  TestFixtures::ScopedTestConfig::Description description;
  description.slots[slot_4] = "Mockingboard";
  const TestFixtures::ScopedTestConfig cfg(description);
  FrontendAbiAudioSources sources{};

  run_core_lifecycle(cfg, sources);

  const std::vector<AudioSourceEvent> expected = {{0, "linapple.speaker"},
                                                  {4, "linapple.mockingboard"}};
  CHECK(unregistered_sources(sources) == expected);
}
#endif

TEST_CASE("Frontend C99 ABI validates machine type and rejects gaps") {
  const FrontendAbiStateGuard guard;

  CHECK(frontend_abi_c_set_machine(linapple_machine_apple2_plus) ==
        linapple_ok);
  CHECK(frontend_abi_c_get_machine() == linapple_machine_apple2_plus);

  CHECK(frontend_abi_c_set_machine(linapple_machine_apple2e_enhanced) ==
        linapple_ok);
  CHECK(frontend_abi_c_get_machine() == linapple_machine_apple2e_enhanced);

  // Interior gap, negative, and above-max values must be rejected without
  // mutating the current machine type.
  CHECK(frontend_abi_c_set_machine(6) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_set_machine(0x0F) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_set_machine(-1) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_set_machine(0x14) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_get_machine() == linapple_machine_apple2e_enhanced);
}

TEST_CASE("Frontend C99 ABI validates keyboard language bounds") {
  const FrontendAbiStateGuard guard;

  CHECK(frontend_abi_c_set_language(linapple_lang_fr) == linapple_ok);
  CHECK(frontend_abi_c_get_language() == linapple_lang_fr);

  CHECK(frontend_abi_c_set_language(linapple_lang_jp_kana) == linapple_ok);
  CHECK(frontend_abi_c_get_language() == linapple_lang_jp_kana);

  CHECK(frontend_abi_c_set_language(0) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_set_language(-1) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_set_language(7) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_get_language() == linapple_lang_jp_kana);
}

TEST_CASE("Disk format capabilities are exposed cleanly via DiskCommands.h") {
  const uint32_t write_cap = frontend_abi_c_disk_cap_write();
  const uint32_t create_cap = frontend_abi_c_disk_cap_create();

  CHECK(write_cap == 0x01U);
  CHECK(create_cap == 0x02U);
  CHECK((write_cap & create_cap) == 0U);
}

TEST_CASE("Frontend C99 ABI peripheral introspection and bounds") {
  const FrontendAbiStateGuard guard;

  const size_t count = frontend_abi_c_peripheral_count();
  CHECK(count > 0U);

  LinapplePeripheralInfo info{};
  CHECK(frontend_abi_c_peripheral_get_info(0, &info) == linapple_ok);
  CHECK(info.id[0] != '\0');
  CHECK(info.name[0] != '\0');
  CHECK(frontend_abi_c_peripheral_get_info(count, &info) ==
        linapple_err_not_found);
  CHECK(frontend_abi_c_peripheral_get_info(0, nullptr) ==
        linapple_err_invalid_argument);

  LinapplePeripheralInfo speaker{};
  CHECK(frontend_abi_c_peripheral_find_info("linapple.speaker", &speaker) ==
        linapple_ok);
  CHECK(std::string(speaker.id) == "linapple.speaker");
  CHECK(speaker.default_slot == 0);
  CHECK(frontend_abi_c_peripheral_find_info("nonexistent.card", &speaker) ==
        linapple_err_not_found);
  CHECK(frontend_abi_c_peripheral_find_info(nullptr, &speaker) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_peripheral_find_info("linapple.speaker", nullptr) ==
        linapple_err_invalid_argument);

  const size_t active_count = frontend_abi_c_peripheral_active_count();
  LinappleSlotDeviceInfo active{};
  CHECK(frontend_abi_c_peripheral_get_active(active_count, &active) ==
        linapple_err_not_found);
  CHECK(frontend_abi_c_peripheral_get_active(0, nullptr) ==
        linapple_err_invalid_argument);

  CHECK(frontend_abi_c_peripheral_slot_of(nullptr) == -1);
  CHECK(frontend_abi_c_peripheral_slot_of("nonexistent.card") == -1);
  CHECK_FALSE(frontend_abi_c_peripheral_present(-1, "linapple.speaker"));
  CHECK_FALSE(frontend_abi_c_peripheral_present(8, "linapple.speaker"));
  CHECK_FALSE(frontend_abi_c_peripheral_present(0, nullptr));

  std::array<char, 64> slot_buf{};
  CHECK(frontend_abi_c_peripheral_get_slot_id(0, slot_buf.data(),
                                              slot_buf.size(), nullptr) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_peripheral_get_slot_id(-1, slot_buf.data(),
                                              slot_buf.size(), nullptr) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_peripheral_get_slot_id(8, slot_buf.data(),
                                              slot_buf.size(), nullptr) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_peripheral_get_slot_id(6, nullptr, 16, nullptr) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_peripheral_get_slot_id(3, slot_buf.data(), 0, nullptr) ==
        linapple_err_not_found);
  CHECK(frontend_abi_c_peripheral_get_slot_id(3, slot_buf.data(),
                                              slot_buf.size(), nullptr) ==
        linapple_err_not_found);

  CHECK_FALSE(frontend_abi_c_peripheral_poll_activity(-1));
  CHECK_FALSE(frontend_abi_c_peripheral_poll_activity(8));
  CHECK(frontend_abi_c_sink_slot_kind(-1) == 0);
  CHECK(frontend_abi_c_sink_slot_kind(0) == 0);
  CHECK(frontend_abi_c_sink_slot_kind(8) == 0);
  CHECK(frontend_abi_c_byte_sink_round_trip());
}

#ifdef ENABLE_PERIPHERAL_DISK
TEST_CASE("S2: slot id reports its required length and never truncates") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::disk_ii_only());
  const TestFixtures::ScopedCore core(cfg);
  constexpr char expected[] = "linapple.disk_II";
  constexpr size_t expected_required = 17;

  size_t required = 0;
  CHECK(frontend_abi_c_peripheral_get_slot_id(6, nullptr, 0, &required) ==
        linapple_err_buffer_too_small);
  CHECK(required == expected_required);

  std::array<char, expected_required> buf{};
  buf.fill('x');
  required = 0;
  CHECK(frontend_abi_c_peripheral_get_slot_id(6, buf.data(), buf.size() - 1,
                                              &required) ==
        linapple_err_buffer_too_small);
  CHECK(buf[0] == '\0');
  CHECK(required == expected_required);

  required = 0;
  CHECK(frontend_abi_c_peripheral_get_slot_id(6, buf.data(), buf.size(),
                                              &required) == linapple_ok);
  CHECK(std::string(buf.data()) == expected);
  CHECK(required == expected_required);

  CHECK(frontend_abi_c_peripheral_get_slot_id(
            1, buf.data(), buf.size(), &required) == linapple_err_not_found);
}

static auto check_extensions_in_three_steps(int slot, const std::string& golden)
    -> void {
  const size_t golden_required = golden.size() + 1;
  size_t required = 0;
  CHECK(frontend_abi_c_get_supported_disk_extensions(
            slot, nullptr, 0, &required) == linapple_err_buffer_too_small);
  CHECK(required == golden_required);

  std::vector<char> buf(golden_required, 'x');
  required = 0;
  CHECK(frontend_abi_c_get_supported_disk_extensions(
            slot, buf.data(), golden_required - 1, &required) ==
        linapple_err_buffer_too_small);
  CHECK(buf[0] == '\0');
  CHECK(required == golden_required);

  required = 0;
  CHECK(frontend_abi_c_get_supported_disk_extensions(
            slot, buf.data(), golden_required, &required) == linapple_ok);
  CHECK(std::string(buf.data()) == golden);
  CHECK(required == golden_required);
}

TEST_CASE(
    "S2: disk extensions report their required length and never "
    "truncate") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::disk_ii_only());
  const TestFixtures::ScopedCore core(cfg);
  constexpr int disk_ii_slot = 6;

  SUBCASE("the Disk II in slot 6 answers with its own list") {
    check_extensions_in_three_steps(disk_ii_slot,
                                    "do;dsk;iie;nb2;nib;po;woz;gz;zip");
  }

#ifdef ENABLE_PERIPHERAL_HARDDISK
  SUBCASE("an empty slot answers with what either card could mount") {
    constexpr int empty_slot = 1;
    check_extensions_in_three_steps(
        empty_slot,
        "do;dsk;iie;nb2;nib;po;woz;gz;zip;"
        "2mg;2img;2meg;do;dsk;nib;nb2;woz;po;hdv;img;gz;zip");
  }
#endif
}
#endif

TEST_CASE("Frontend C99 ABI host time source controls and validation") {
  const FrontendAbiStateGuard guard;

  CHECK(frontend_abi_c_time_set_source(nullptr) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_time_get_source(nullptr) ==
        linapple_err_invalid_argument);
  CHECK_FALSE(frontend_abi_c_time_get_current(nullptr));

  // Fixed UTC time: 1986-07-04 12:34:56 UTC = 520864496.
  constexpr int64_t july_4_1986_utc = 520864496;
  LinappleTimeSourceConfig fixed_cfg{};
  fixed_cfg.mode = linapple_time_source_fixed;
  fixed_cfg.fixed_unix_seconds = july_4_1986_utc;
  fixed_cfg.utc_offset_seconds = 0;
  CHECK(frontend_abi_c_time_set_source(&fixed_cfg) == linapple_ok);

  LinappleTimeSourceConfig readback{};
  CHECK(frontend_abi_c_time_get_source(&readback) == linapple_ok);
  CHECK(readback.mode == linapple_time_source_fixed);
  CHECK(readback.fixed_unix_seconds == july_4_1986_utc);
  CHECK(readback.utc_offset_seconds == 0);

  LinappleLocalTime now{};
  CHECK(frontend_abi_c_time_get_current(&now));
  CHECK(now.unix_seconds == july_4_1986_utc);
  CHECK(now.year == 1986);
  CHECK(now.month == 7);
  CHECK(now.day_of_month == 4);
  CHECK(now.hour == 12);
  CHECK(now.minute == 34);
  CHECK(now.second == 56);

  // UTC-5 offset shifts local hour from 12 to 7.
  fixed_cfg.utc_offset_seconds = -18000;
  CHECK(frontend_abi_c_time_set_source(&fixed_cfg) == linapple_ok);
  CHECK(frontend_abi_c_time_get_current(&now));
  CHECK(now.hour == 7);
  CHECK(now.minute == 34);
  CHECK(now.second == 56);

  // Exact UTC offset boundaries accepted; out-of-range and invalid mode
  // rejected without clobbering active config.
  fixed_cfg.utc_offset_seconds = -43200;
  CHECK(frontend_abi_c_time_set_source(&fixed_cfg) == linapple_ok);
  fixed_cfg.utc_offset_seconds = 50400;
  CHECK(frontend_abi_c_time_set_source(&fixed_cfg) == linapple_ok);

  LinappleTimeSourceConfig bad_cfg = fixed_cfg;
  bad_cfg.utc_offset_seconds = -43201;
  CHECK(frontend_abi_c_time_set_source(&bad_cfg) ==
        linapple_err_invalid_argument);
  bad_cfg.utc_offset_seconds = 50401;
  CHECK(frontend_abi_c_time_set_source(&bad_cfg) ==
        linapple_err_invalid_argument);
  constexpr int invalid_time_mode = 99;
  std::memcpy(&bad_cfg.mode, &invalid_time_mode, sizeof(invalid_time_mode));
  bad_cfg.utc_offset_seconds = 0;
  CHECK(frontend_abi_c_time_set_source(&bad_cfg) ==
        linapple_err_invalid_argument);

  CHECK(frontend_abi_c_time_get_source(&readback) == linapple_ok);
  CHECK(readback.mode == linapple_time_source_fixed);
  CHECK(readback.utc_offset_seconds == 50400);

  // Offset mode shifts live host clock by offset_seconds.
  LinappleTimeSourceConfig host_cfg{};
  host_cfg.mode = linapple_time_source_host;
  CHECK(frontend_abi_c_time_set_source(&host_cfg) == linapple_ok);
  LinappleLocalTime host_now{};
  CHECK(frontend_abi_c_time_get_current(&host_now));

  constexpr int64_t one_hour = 3600;
  LinappleTimeSourceConfig offset_cfg{};
  offset_cfg.mode = linapple_time_source_offset;
  offset_cfg.offset_seconds = one_hour;
  CHECK(frontend_abi_c_time_set_source(&offset_cfg) == linapple_ok);
  CHECK(frontend_abi_c_time_get_source(&readback) == linapple_ok);
  CHECK(readback.mode == linapple_time_source_offset);
  CHECK(readback.offset_seconds == one_hour);

  LinappleLocalTime shifted_now{};
  CHECK(frontend_abi_c_time_get_current(&shifted_now));
  const int64_t delta = shifted_now.unix_seconds - host_now.unix_seconds;
  CHECK(delta >= one_hour - 2);
  CHECK(delta <= one_hour + 5);
}

static auto fixed_time_source(int64_t unix_seconds, int32_t utc_offset_seconds)
    -> LinappleTimeSourceConfig {
  LinappleTimeSourceConfig config{};
  config.mode = linapple_time_source_fixed;
  config.fixed_unix_seconds = unix_seconds;
  config.utc_offset_seconds = utc_offset_seconds;
  return config;
}

static auto check_time_source_is(const LinappleTimeSourceConfig& expected)
    -> void {
  LinappleTimeSourceConfig readback{};
  CHECK(frontend_abi_c_time_get_source(&readback) == linapple_ok);
  CHECK(readback.mode == expected.mode);
  CHECK(readback.utc_offset_seconds == expected.utc_offset_seconds);
  CHECK(readback.fixed_unix_seconds == expected.fixed_unix_seconds);
  CHECK(readback.offset_seconds == expected.offset_seconds);
}

TEST_CASE("Frontend C99 ABI host time source keeps to a 16-bit year") {
  // Seam S2: linapple_time_set_source, get_source and get_current.
  const FrontendAbiStateGuard guard;
  constexpr int64_t last_second_of_year_65535 = 2005949145599;
  constexpr int64_t first_second_of_year_0 = -62167219200;
  const LinappleTimeSourceConfig kept = fixed_time_source(520864496, 0);
  REQUIRE(frontend_abi_c_time_set_source(&kept) == linapple_ok);

  SUBCASE("year 65535 is accepted") {
    const LinappleTimeSourceConfig last =
        fixed_time_source(last_second_of_year_65535, 0);
    CHECK(frontend_abi_c_time_set_source(&last) == linapple_ok);
    LinappleLocalTime now{};
    CHECK(frontend_abi_c_time_get_current(&now));
    CHECK(now.year == 65535);
    CHECK(now.month == 12);
    CHECK(now.day_of_month == 31);
    CHECK(now.hour == 23);
    CHECK(now.minute == 59);
    CHECK(now.second == 59);
  }

  SUBCASE("year 65536 is refused and the source kept") {
    const LinappleTimeSourceConfig past =
        fixed_time_source(last_second_of_year_65535 + 1, 0);
    CHECK(frontend_abi_c_time_set_source(&past) ==
          linapple_err_invalid_argument);
    check_time_source_is(kept);
  }

  SUBCASE("year 0 is accepted") {
    const LinappleTimeSourceConfig first =
        fixed_time_source(first_second_of_year_0, 0);
    CHECK(frontend_abi_c_time_set_source(&first) == linapple_ok);
    LinappleLocalTime now{};
    CHECK(frontend_abi_c_time_get_current(&now));
    CHECK(now.year == 0);
    CHECK(now.month == 1);
    CHECK(now.day_of_month == 1);
  }

  SUBCASE("year -1 is refused and the source kept") {
    const LinappleTimeSourceConfig before =
        fixed_time_source(first_second_of_year_0 - 1, 0);
    CHECK(frontend_abi_c_time_set_source(&before) ==
          linapple_err_invalid_argument);
    check_time_source_is(kept);
  }

  SUBCASE("a UTC offset that carries the local year past 65535 is refused") {
    const LinappleTimeSourceConfig late =
        fixed_time_source(2005949142000, 7200);
    CHECK(frontend_abi_c_time_set_source(&late) ==
          linapple_err_invalid_argument);
    check_time_source_is(kept);
  }

  SUBCASE("a UTC offset that carries the local year below 0 is refused") {
    const LinappleTimeSourceConfig early =
        fixed_time_source(-62167215600, -7200);
    CHECK(frontend_abi_c_time_set_source(&early) ==
          linapple_err_invalid_argument);
    check_time_source_is(kept);
  }

  SUBCASE("the largest offset is refused") {
    LinappleTimeSourceConfig offset{};
    offset.mode = linapple_time_source_offset;
    offset.offset_seconds = INT64_MAX;
    CHECK(frontend_abi_c_time_set_source(&offset) ==
          linapple_err_invalid_argument);
    check_time_source_is(kept);
  }

  SUBCASE("the smallest offset is refused") {
    LinappleTimeSourceConfig offset{};
    offset.mode = linapple_time_source_offset;
    offset.offset_seconds = INT64_MIN;
    CHECK(frontend_abi_c_time_set_source(&offset) ==
          linapple_err_invalid_argument);
    check_time_source_is(kept);
  }

#if LINAPPLE_TIME_T_SIZE == 4
  SUBCASE("a 32-bit time_t takes its last second and refuses the next") {
    const LinappleTimeSourceConfig last = fixed_time_source(2147483647, 0);
    CHECK(frontend_abi_c_time_set_source(&last) == linapple_ok);
    const LinappleTimeSourceConfig past = fixed_time_source(2147483648, 0);
    CHECK(frontend_abi_c_time_set_source(&past) ==
          linapple_err_invalid_argument);
    check_time_source_is(last);
  }
#endif
}

TEST_CASE("Frontend C99 ABI host time source is safe to set while read") {
  // Seam S2. ThreadSanitizer is the oracle for the lock: the values below
  // pass on an unlocked build whenever the 24-byte copy happens not to tear.
  const FrontendAbiStateGuard guard;
  constexpr size_t iterations = 1000;
  const LinappleTimeSourceConfig config_a = fixed_time_source(520864496, 0);
  const LinappleTimeSourceConfig config_b = fixed_time_source(1700000000, 3600);
  REQUIRE(frontend_abi_c_time_set_source(&config_a) == linapple_ok);

  const std::array<LinappleTimeSourceConfig, 2> alternating = {config_b,
                                                               config_a};
  std::atomic<int> refused_sets{0};
  std::thread writer([&] {
    for (size_t i = 0; i < iterations; ++i) {
      refused_sets +=
          static_cast<int>(frontend_abi_c_time_set_source(
                               &alternating.at(i % 2)) != linapple_ok);
    }
  });

  std::vector<int64_t> sources;
  std::vector<int64_t> currents;
  sources.reserve(iterations);
  currents.reserve(iterations);
  for (size_t i = 0; i < iterations; ++i) {
    LinappleTimeSourceConfig readback{};
    frontend_abi_c_time_get_source(&readback);
    sources.push_back(readback.fixed_unix_seconds);
    LinappleLocalTime now{};
    frontend_abi_c_time_get_current(&now);
    currents.push_back(now.unix_seconds);
  }
  writer.join();

  CHECK(refused_sets == 0);
  for (const int64_t seen : sources) {
    CHECK((seen == config_a.fixed_unix_seconds ||
           seen == config_b.fixed_unix_seconds));
  }
  for (const int64_t seen : currents) {
    CHECK((seen == config_a.fixed_unix_seconds ||
           seen == config_b.fixed_unix_seconds));
  }
}

namespace {
constexpr uint16_t program_at = 0x0300;
constexpr uint32_t program_cycle_cap = 1000;
constexpr uint16_t col80_on = 0xC00D;
constexpr uint16_t store80_on = 0xC001;
constexpr uint16_t page2_off = 0xC054;
constexpr uint16_t page2_on = 0xC055;
constexpr uint8_t op_lda_imm = 0xA9;
constexpr uint8_t op_sta_abs = 0x8D;

auto lda_imm(uint8_t value) -> std::vector<uint8_t> {
  return {op_lda_imm, value};
}

auto sta_abs(uint16_t addr) -> std::vector<uint8_t> {
  return {op_sta_abs, static_cast<uint8_t>(addr & 0xFFU),
          static_cast<uint8_t>(addr >> 8U)};
}

// Written by a running 6502 rather than poked, so the soft switches bank the
// writes as the machine does.
auto run_6502(std::initializer_list<std::vector<uint8_t>> instructions)
    -> void {
  std::vector<uint8_t> program;
  for (const std::vector<uint8_t>& instruction : instructions) {
    program.insert(program.end(), instruction.begin(), instruction.end());
  }
  TestFixtures::ScopedCore::poke(program_at, program.data(), program.size());
  TestFixtures::enter_at({program_at, 0, 0, 0});
  const auto done = static_cast<uint16_t>(program_at + program.size());
  TestFixtures::step_until_pc(done, program_cycle_cap);
  REQUIRE(cpu_get_registers()->pc == done);
}

auto read_text_screen() -> LinappleTextScreen {
  LinappleTextScreen text{};
  REQUIRE(frontend_abi_c_video_read_text_screen(&text));
  return text;
}
}  // namespace

static auto read_whole_file(const std::string& path) -> std::string {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

TEST_CASE("S2: snapshot save to a file replaces the target atomically") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  const TestFixtures::ScopedTempDir dir;
  const std::string state = dir.path() + "/state.aws";

  SUBCASE("a foreign .tmp file beside the target is left alone") {
    const std::string foreign = state + ".tmp";
    const std::string sentinel = "not a save state";
    std::ofstream(foreign, std::ios::binary) << sentinel;
    CHECK(frontend_abi_c_snapshot_save_file(state.c_str()) == linapple_ok);
    CHECK(read_whole_file(foreign) == sentinel);
    CHECK(TestFixtures::list_dir(dir.path()) ==
          std::vector<std::string>{"state.aws", "state.aws.tmp"});
    CHECK(frontend_abi_c_snapshot_load_file(state.c_str()) == linapple_ok);
  }

  SUBCASE("a failed commit leaves no temp file") {
    REQUIRE(mkdir(state.c_str(), S_IRWXU) == 0);
    CHECK(frontend_abi_c_snapshot_save_file(state.c_str()) == linapple_err_io);
    CHECK(TestFixtures::list_dir(dir.path()) ==
          std::vector<std::string>{"state.aws"});
    struct stat target{};
    REQUIRE(stat(state.c_str(), &target) == 0);
    CHECK(S_ISDIR(target.st_mode));
  }

  SUBCASE("an overwrite replaces the whole file") {
    std::ofstream(state, std::ios::binary) << std::string(16, '\x5A');
    CHECK(frontend_abi_c_snapshot_save_file(state.c_str()) == linapple_ok);
    struct stat saved{};
    REQUIRE(stat(state.c_str(), &saved) == 0);
    CHECK(saved.st_size == 134200);
    CHECK(frontend_abi_c_snapshot_load_file(state.c_str()) == linapple_ok);
  }
}

TEST_CASE("Frontend C99 ABI snapshot save/load memory and file contracts") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  const TestFixtures::ScopedTempDir tmp;

  uint8_t dummy = 0;
  CHECK(frontend_abi_c_snapshot_save_mem(nullptr, nullptr) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_snapshot_save_mem(&dummy, nullptr) ==
        linapple_err_invalid_argument);

  size_t required = 0;
  CHECK(frontend_abi_c_snapshot_save_mem(nullptr, &required) == linapple_ok);
  CHECK(required == 134200U);

  std::vector<uint8_t> small_buf(required - 1, 0);
  size_t small_size = small_buf.size();
  CHECK(frontend_abi_c_snapshot_save_mem(small_buf.data(), &small_size) ==
        linapple_err_buffer_too_small);
  CHECK(small_size == required);

  // Oversized buffer reports exact written byte count.
  std::vector<uint8_t> snap_buf(required + 64, 0);
  size_t written = snap_buf.size();
  CHECK(frontend_abi_c_snapshot_save_mem(snap_buf.data(), &written) ==
        linapple_ok);
  CHECK(written == required);

  // Invalid load_mem inputs.
  CHECK(frontend_abi_c_snapshot_load_mem(nullptr, 0) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_snapshot_load_mem(nullptr, required) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_snapshot_load_mem(snap_buf.data(), 16) ==
        linapple_err_invalid_argument);

  // Corrupted header tag is rejected.
  std::vector<uint8_t> corrupt = snap_buf;
  corrupt[0] ^= 0xFFU;
  CHECK(frontend_abi_c_snapshot_load_mem(corrupt.data(), required) ==
        linapple_err_invalid_argument);

  // Valid in-memory round-trip succeeds.
  CHECK(frontend_abi_c_snapshot_load_mem(snap_buf.data(), required) ==
        linapple_ok);

  // File API validation & round-trip.
  CHECK(frontend_abi_c_snapshot_save_file(nullptr) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_snapshot_save_file("") == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_snapshot_load_file(nullptr) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_snapshot_load_file("") == linapple_err_invalid_argument);

  const std::string missing_file = tmp.path() + "/does_not_exist.aws";
  CHECK(frontend_abi_c_snapshot_load_file(missing_file.c_str()) ==
        linapple_err_not_found);

  const std::string bad_parent = tmp.path() + "/no_such_dir/state.aws";
  CHECK(frontend_abi_c_snapshot_save_file(bad_parent.c_str()) ==
        linapple_err_io);

  const std::string truncated_file = tmp.path() + "/truncated.aws";
  std::ofstream(truncated_file, std::ios::binary) << std::string(8, '\x5A');
  CHECK(frontend_abi_c_snapshot_load_file(truncated_file.c_str()) ==
        linapple_err_invalid_argument);

  const std::string good_file = tmp.path() + "/state.aws";
  CHECK(frontend_abi_c_snapshot_save_file(good_file.c_str()) == linapple_ok);
  CHECK(frontend_abi_c_snapshot_load_file(good_file.c_str()) == linapple_ok);
}

// minimal.aws names a Parallel Printer, an SSC and a Mockingboard, and a save
// state is refused unless the machine holds the cards it names.
#if defined(ENABLE_PERIPHERAL_PRINTER) &&      \
    defined(ENABLE_PERIPHERAL_SUPER_SERIAL) && \
    defined(ENABLE_PERIPHERAL_MOCKINGBOARD)
TEST_CASE("S2: a save state from before the slot trailer loads") {
  const FrontendAbiStateGuard guard;
  TestFixtures::ScopedTestConfig::Description description;
  description.slots.at(0) = "Parallel Printer";
  description.slots.at(1) = "Super Serial Card";
  description.slots.at(3) = "Mockingboard";
  const TestFixtures::ScopedTestConfig cfg(description);
  const TestFixtures::ScopedCore core(cfg);
  const std::string legacy = TestFixtures::get_fixture_path("minimal.aws");

  SUBCASE("from a file") {
    CHECK(frontend_abi_c_snapshot_load_file(legacy.c_str()) == linapple_ok);
  }

  SUBCASE("from a buffer") {
    const std::string bytes = read_whole_file(legacy);
    REQUIRE(bytes.size() == 132344U);
    CHECK(frontend_abi_c_snapshot_load_mem(bytes.data(), bytes.size()) ==
          linapple_ok);
  }
}
#endif

TEST_CASE("S2: a save state of another version is refused") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  constexpr size_t version_offset = 4;

  std::vector<uint8_t> state(134200);
  size_t size = state.size();
  REQUIRE(frontend_abi_c_snapshot_save_mem(state.data(), &size) == linapple_ok);
  ++state[version_offset];
  CHECK(frontend_abi_c_snapshot_load_mem(state.data(), size) ==
        linapple_err_invalid_argument);
}

TEST_CASE("S2: machine state survives a save state round trip") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  const TestFixtures::ScopedTempDir tmp;

  SUBCASE("through memory") {
    run_6502({lda_imm(0xC1), sta_abs(0x0400)});
    std::vector<uint8_t> state(134200);
    size_t size = state.size();
    REQUIRE(frontend_abi_c_snapshot_save_mem(state.data(), &size) ==
            linapple_ok);
    run_6502({lda_imm(0xA0), sta_abs(0x0400)});
    REQUIRE(frontend_abi_c_snapshot_load_mem(state.data(), size) ==
            linapple_ok);
    CHECK(read_text_screen().cells[0][0] == 0xC1);
  }

  SUBCASE("through a file") {
    const std::string path = tmp.path() + "/state.aws";
    run_6502({lda_imm(0xC1), sta_abs(0x0400)});
    REQUIRE(frontend_abi_c_snapshot_save_file(path.c_str()) == linapple_ok);
    run_6502({lda_imm(0xA0), sta_abs(0x0400)});
    REQUIRE(frontend_abi_c_snapshot_load_file(path.c_str()) == linapple_ok);
    CHECK(read_text_screen().cells[0][0] == 0xC1);
  }
}

TEST_CASE("Frontend C99 ABI custom ROM and app mode validation") {
  const FrontendAbiStateGuard guard;

  constexpr size_t custom_rom_size = 12288;
  const std::vector<uint8_t> rom(custom_rom_size, 0xEA);
  CHECK(frontend_abi_c_set_custom_rom(nullptr, 16) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_set_custom_rom(rom.data(), rom.size()) == linapple_ok);
  CHECK(frontend_abi_c_set_custom_rom(rom.data(), 0) == linapple_ok);
  CHECK(frontend_abi_c_set_custom_rom(nullptr, 0) == linapple_ok);

  CHECK(frontend_abi_c_set_mode(app_mode_logo) == linapple_ok);
  CHECK(frontend_abi_c_get_mode() == app_mode_logo);
  CHECK(frontend_abi_c_set_mode(app_mode_exit) == linapple_ok);
  CHECK(frontend_abi_c_get_mode() == app_mode_exit);

  CHECK(frontend_abi_c_set_mode(-1) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_set_mode(app_mode_exit + 1) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_set_mode(99) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_get_mode() == app_mode_exit);
}

// S2: debug and stepping need the debugger entered, so only
// linapple_debug_enter reaches them.
TEST_CASE("S2: set_mode refuses the debugger's modes") {
  const FrontendAbiStateGuard guard;

  CHECK(frontend_abi_c_set_mode(app_mode_running) == linapple_ok);
  CHECK(frontend_abi_c_set_mode(app_mode_debug) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_get_mode() == app_mode_running);
  CHECK(frontend_abi_c_set_mode(app_mode_stepping) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_get_mode() == app_mode_running);
}

// S2: the 6502 clock and the frame length belong to the video standard, so
// choosing one sets the others.
TEST_CASE("S2: the clock rate follows the video standard") {
  const FrontendAbiStateGuard guard;

  CHECK(frontend_abi_c_video_set_standard(linapple_video_standard_pal) ==
        linapple_ok);
  CHECK(frontend_abi_c_get_clock_hz() == 1015625.0);
  CHECK(frontend_abi_c_video_get_cycles_per_frame() == 20280);

  CHECK(frontend_abi_c_video_set_standard(linapple_video_standard_ntsc) ==
        linapple_ok);
  CHECK(frontend_abi_c_get_clock_hz() == 1020484.4497607657);
  CHECK(frontend_abi_c_video_get_cycles_per_frame() == 17030);
}

TEST_CASE("S2: full speed reports turbo once a frame has run") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  REQUIRE(frontend_abi_c_set_mode(app_mode_running) == linapple_ok);
  const bool saved_disk_turbo = frontend_abi_c_set_disk_turbo(false);

  frontend_abi_c_set_turbo(true);
  frontend_abi_c_run_frame(17030);
  CHECK(frontend_abi_c_is_full_speed());

  frontend_abi_c_set_turbo(false);
  frontend_abi_c_run_frame(17030);
  CHECK_FALSE(frontend_abi_c_is_full_speed());

  frontend_abi_c_set_disk_turbo(saved_disk_turbo);
}

TEST_CASE("Frontend C99 ABI video controls, frame acquire, and text screen") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);

  // Mode round-trip & invalid rejection.
  CHECK(frontend_abi_c_video_set_mode(linapple_video_color_standard) ==
        linapple_ok);
  CHECK(frontend_abi_c_video_get_mode() == linapple_video_color_standard);
  CHECK(frontend_abi_c_video_set_mode(-1) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_video_set_mode(linapple_video_num_modes) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_video_get_mode() == linapple_video_color_standard);

  const LinappleVideoMode cycled = frontend_abi_c_video_cycle_mode();
  CHECK(cycled != linapple_video_color_standard);
  CHECK(frontend_abi_c_video_get_mode() == cycled);

  // Video standard round-trip & invalid rejection.
  CHECK(frontend_abi_c_video_set_standard(linapple_video_standard_pal) ==
        linapple_ok);
  CHECK(frontend_abi_c_video_get_standard() == linapple_video_standard_pal);
  CHECK(frontend_abi_c_video_set_standard(linapple_video_standard_ntsc) ==
        linapple_ok);
  CHECK(frontend_abi_c_video_get_standard() == linapple_video_standard_ntsc);
  CHECK(frontend_abi_c_video_set_standard(-1) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_video_set_standard(99) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_video_get_standard() == linapple_video_standard_ntsc);

  // Monochrome RGB, budget mode, show LEDs, frame ready.
  constexpr uint32_t test_rgb = 0x00123456U;
  frontend_abi_c_video_set_monochrome_rgb(test_rgb);
  CHECK(frontend_abi_c_video_get_monochrome_rgb() == test_rgb);

  frontend_abi_c_video_set_budget_mode(true);
  CHECK(frontend_abi_c_video_get_budget_mode());
  frontend_abi_c_video_set_budget_mode(false);
  CHECK_FALSE(frontend_abi_c_video_get_budget_mode());

  frontend_abi_c_video_set_show_leds(false);
  CHECK_FALSE(frontend_abi_c_video_get_show_leds());
  frontend_abi_c_video_set_show_leds(true);
  CHECK(frontend_abi_c_video_get_show_leds());

  frontend_abi_c_video_set_frame_ready(true);
  CHECK(frontend_abi_c_video_is_frame_ready());
  frontend_abi_c_video_set_frame_ready(false);
  CHECK_FALSE(frontend_abi_c_video_is_frame_ready());

  // Frame acquisition & text screen snapshot contracts.
  CHECK(frontend_abi_c_video_acquire_frame(nullptr) ==
        linapple_err_invalid_argument);
  LinappleFrameView view{};
  REQUIRE(frontend_abi_c_video_acquire_frame(&view) == linapple_ok);
  CHECK(view.pixels != nullptr);
  CHECK(view.width == linapple_video_width);
  CHECK(view.height == linapple_video_height);
  CHECK(view.pitch_bytes == 2240);
  CHECK(frontend_abi_c_video_release_frame() == linapple_ok);

  CHECK_FALSE(frontend_abi_c_video_read_text_screen(nullptr));
  LinappleTextScreen text{};
  CHECK(frontend_abi_c_video_read_text_screen(&text));
}

TEST_CASE("S2: the text screen shows what the 6502 wrote") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);

  SUBCASE("40 columns on page 1, rows interleaved") {
    run_6502({lda_imm(0xC1), sta_abs(0x0400), lda_imm(0xC2), sta_abs(0x0480),
              lda_imm(0xC5), sta_abs(0x0428)});
    const LinappleTextScreen text = read_text_screen();
    CHECK(text.cells[0][0] == 0xC1);
    CHECK(text.cells[1][0] == 0xC2);
    CHECK(text.cells[8][0] == 0xC5);
    CHECK(text.is_80col == 0);
  }

  SUBCASE("PAGE2 with 80STORE off shows page 2") {
    run_6502({sta_abs(page2_on), lda_imm(0xC3), sta_abs(0x0800)});
    CHECK(read_text_screen().cells[0][0] == 0xC3);
  }

  SUBCASE("PAGE2 with 80STORE on still shows page 1") {
    run_6502({lda_imm(0xC4), sta_abs(0x0400), lda_imm(0xC8), sta_abs(0x0800),
              sta_abs(store80_on), sta_abs(page2_on)});
    CHECK(read_text_screen().cells[0][0] == 0xC4);
  }

  SUBCASE("80 columns take even columns from aux and odd from main") {
    run_6502({sta_abs(col80_on), sta_abs(store80_on), sta_abs(page2_on),
              lda_imm(0xC6), sta_abs(0x0400), sta_abs(page2_off), lda_imm(0xC7),
              sta_abs(0x0400)});
    const LinappleTextScreen text = read_text_screen();
    CHECK(text.cells[0][0] == 0xC6);
    CHECK(text.cells[0][1] == 0xC7);
    CHECK(text.is_80col == 1);
  }

  SUBCASE("the cursor is the Monitor's CH and CV") {
    run_6502({lda_imm(5), sta_abs(0x0024), lda_imm(7), sta_abs(0x0025)});
    const LinappleTextScreen text = read_text_screen();
    CHECK(text.cursor_x == 5);
    CHECK(text.cursor_y == 7);
  }
}

TEST_CASE("S2: a nested frame acquire is refused") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);

  LinappleFrameView view{};
  REQUIRE(frontend_abi_c_video_acquire_frame(&view) == linapple_ok);
  LinappleFrameView nested{};
  CHECK(frontend_abi_c_video_acquire_frame(&nested) == linapple_err_busy);
  CHECK(frontend_abi_c_video_release_frame() == linapple_ok);
}

TEST_CASE("S2: a frame release lets another thread in") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  TestFixtures::OrderLog log;

  LinappleFrameView view{};
  REQUIRE(frontend_abi_c_video_acquire_frame(&view) == linapple_ok);
  FrameContention b = contend_for_video_frame(log);
  REQUIRE(b.started.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  std::this_thread::sleep_for(TestFixtures::settle_window);
  const int main_release_stamp = log.stamp();
  CHECK(frontend_abi_c_video_release_frame() == linapple_ok);
  REQUIRE(b.result.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  const FrameContender contender = b.result.get();
  CHECK(contender.acquire_status == linapple_ok);
  CHECK(contender.release_status == linapple_ok);
  CHECK(contender.acquired_stamp > main_release_stamp);
}

TEST_CASE("S2: a frame release with nothing held is refused") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  TestFixtures::OrderLog log;

  CHECK(frontend_abi_c_video_release_frame() == linapple_err_invalid_argument);

  LinappleFrameView view{};
  REQUIRE(frontend_abi_c_video_acquire_frame(&view) == linapple_ok);
  FrameContention b = contend_for_video_frame(log);
  REQUIRE(b.started.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  std::this_thread::sleep_for(TestFixtures::settle_window);
  const int main_release_stamp = log.stamp();
  CHECK(frontend_abi_c_video_release_frame() == linapple_ok);
  REQUIRE(b.result.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  const FrameContender contender = b.result.get();
  CHECK(contender.acquire_status == linapple_ok);
  CHECK(contender.release_status == linapple_ok);
  CHECK(contender.acquired_stamp > main_release_stamp);
}

TEST_CASE("S2: a frame release from a thread that holds nothing is refused") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  TestFixtures::OrderLog log;

  LinappleFrameView view{};
  REQUIRE(frontend_abi_c_video_acquire_frame(&view) == linapple_ok);
  auto foreign_release = std::async(
      std::launch::async, [] { return frontend_abi_c_video_release_frame(); });
  REQUIRE(foreign_release.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  CHECK(foreign_release.get() == linapple_err_invalid_argument);

  FrameContention c = contend_for_video_frame(log);
  REQUIRE(c.started.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  std::this_thread::sleep_for(TestFixtures::settle_window);
  const int main_release_stamp = log.stamp();
  CHECK(frontend_abi_c_video_release_frame() == linapple_ok);
  REQUIRE(c.result.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  const FrameContender contender = c.result.get();
  CHECK(contender.acquire_status == linapple_ok);
  CHECK(contender.acquired_stamp > main_release_stamp);
}

namespace {

using FrameAcquireFn = LinappleStatus (*)(LinappleFrameView*);

auto frame_crc(FrameAcquireFn acquire) -> uint32_t {
  LinappleFrameView view{};
  REQUIRE(acquire(&view) == linapple_ok);
  const uint32_t crc =
      crc32_compute(view.pixels, static_cast<size_t>(view.pitch_bytes) *
                                     static_cast<size_t>(view.height));
  REQUIRE(frontend_abi_c_video_release_frame() == linapple_ok);
  return crc;
}

}  // namespace

TEST_CASE("S2: the frame without overlay is the frame with the LEDs off") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  TestFixtures::run_until_frame_ready();

  constexpr int led_show_frames = 100;
  frontend_abi_c_video_set_show_leds(true);
  linapple_video_set_status_leds(1, 0, 0, led_show_frames);
  linapple_video_redraw();
  const uint32_t with_leds = frame_crc(frontend_abi_c_video_acquire_frame);
  const uint32_t without_overlay =
      frame_crc(frontend_abi_c_video_acquire_frame_without_overlay);

  frontend_abi_c_video_set_show_leds(false);
  linapple_video_redraw();
  const uint32_t leds_off = frame_crc(frontend_abi_c_video_acquire_frame);

  CHECK(without_overlay == leds_off);
  CHECK(without_overlay != with_leds);
}

#if ENABLE_DEBUGGER
namespace {
struct DebuggerSession {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg{
      TestFixtures::ScopedTestConfig::enhanced_2e_only()};
  const TestFixtures::ScopedCore core{cfg};

  DebuggerSession() {
    frontend_abi_c_debug_set_enabled(true);
    linapple_debug_enter();
  }
  ~DebuggerSession() { linapple_debug_exit(); }

  DebuggerSession(const DebuggerSession&) = delete;
  auto operator=(const DebuggerSession&) -> DebuggerSession& = delete;
  DebuggerSession(DebuggerSession&&) = delete;
  auto operator=(DebuggerSession&&) -> DebuggerSession& = delete;
};
}  // namespace

TEST_CASE("S2: a nested debug frame acquire is refused") {
  const DebuggerSession debugger;
  LinappleFrameView view{};
  REQUIRE(frontend_abi_c_debug_acquire_frame(&view) == linapple_ok);
  LinappleFrameView nested{};
  CHECK(frontend_abi_c_debug_acquire_frame(&nested) == linapple_err_busy);
  CHECK(frontend_abi_c_debug_release_frame() == linapple_ok);
}

TEST_CASE("S2: a held debug frame does not hold the video frame") {
  const DebuggerSession debugger;
  TestFixtures::OrderLog log;
  LinappleFrameView view{};
  REQUIRE(frontend_abi_c_debug_acquire_frame(&view) == linapple_ok);
  FrameContention b = contend_for_video_frame(log);
  REQUIRE(b.result.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  CHECK(b.result.get().acquire_status == linapple_ok);
  CHECK(frontend_abi_c_debug_release_frame() == linapple_ok);
}

TEST_CASE("S2: a held debug frame excludes another debug acquire") {
  const DebuggerSession debugger;
  TestFixtures::OrderLog log;
  LinappleFrameView view{};
  REQUIRE(frontend_abi_c_debug_acquire_frame(&view) == linapple_ok);
  FrameContention b =
      acquire_release_on_thread(frontend_abi_c_debug_acquire_frame,
                                frontend_abi_c_debug_release_frame, log);
  REQUIRE(b.started.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  std::this_thread::sleep_for(TestFixtures::settle_window);
  const int main_release_stamp = log.stamp();
  CHECK(frontend_abi_c_debug_release_frame() == linapple_ok);
  REQUIRE(b.result.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  const FrameContender contender = b.result.get();
  CHECK(contender.acquire_status == linapple_ok);
  CHECK(contender.release_status == linapple_ok);
  CHECK(contender.acquired_stamp > main_release_stamp);
}

TEST_CASE("S2: the debug frame is the 560x384 debugger surface") {
  const DebuggerSession debugger;
  LinappleFrameView view{};
  REQUIRE(frontend_abi_c_debug_acquire_frame(&view) == linapple_ok);
  CHECK(view.width == 560);
  CHECK(view.height == 384);
  CHECK(view.pitch_bytes == 2240);
  CHECK(frontend_abi_c_debug_release_frame() == linapple_ok);
}
#endif

namespace {
struct SequenceRecorder {
  std::vector<uint64_t> seqs;
};

auto record_frame_seq(void* ctx, const LinappleFrameView* frame) -> void {
  static_cast<SequenceRecorder*>(ctx)->seqs.push_back(frame->frame_seq);
}

struct DeliveryRace {
  TestFixtures::OrderLog log;
  std::promise<void> go;
  std::promise<void> started;
  int callback_return_stamp = 0;
};

struct RaceContender {
  LinappleStatus acquire_status;
  int acquired_stamp;
};

// The contender waits for the callback to be running, so its acquire can only
// land before callback_return_stamp if delivery does not hold the frame lock.
auto contend_during_delivery(DeliveryRace& race) -> std::future<RaceContender> {
  std::future<void> go = race.go.get_future();
  return std::async(
      std::launch::async,
      [&race](std::future<void> go_signal) {
        go_signal.wait();
        race.started.set_value();
        LinappleFrameView view{};
        const LinappleStatus acquire_status =
            frontend_abi_c_video_acquire_frame(&view);
        const int acquired_stamp = race.log.stamp();
        frontend_abi_c_video_release_frame();
        return RaceContender{acquire_status, acquired_stamp};
      },
      std::move(go));
}

auto hold_delivery_until_contender_waits(DeliveryRace& race) -> void {
  race.go.set_value();
  race.started.get_future().wait_for(TestFixtures::contender_deadline);
  std::this_thread::sleep_for(TestFixtures::settle_window);
  race.callback_return_stamp = race.log.stamp();
}

auto race_descriptor_frame(void* ctx, const LinappleFrameView* frame) -> void {
  (void)frame;
  hold_delivery_until_contender_waits(*static_cast<DeliveryRace*>(ctx));
}

auto read_frame_seq() -> uint64_t {
  LinappleFrameView view{};
  REQUIRE(frontend_abi_c_video_acquire_frame(&view) == linapple_ok);
  REQUIRE(frontend_abi_c_video_release_frame() == linapple_ok);
  return view.frame_seq;
}
}  // namespace

TEST_CASE("S2: frame_seq holds while no new pixels are produced") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  REQUIRE(frontend_abi_c_set_mode(app_mode_running) == linapple_ok);
  TestFixtures::run_until_frame_ready();
  REQUIRE(frontend_abi_c_video_is_frame_ready());

  const uint64_t s0 = read_frame_seq();
  linapple_run_frame(1);
  linapple_run_frame(1);
  linapple_run_frame(1);
  CHECK(read_frame_seq() == s0);
}

TEST_CASE("S2: frame_seq advances by one for one new frame") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  REQUIRE(frontend_abi_c_set_mode(app_mode_running) == linapple_ok);
  TestFixtures::run_until_frame_ready();
  REQUIRE(frontend_abi_c_video_is_frame_ready());

  const uint64_t s0 = read_frame_seq();
  linapple_run_frame(linapple_get_frame_cycles());
  CHECK(read_frame_seq() == s0 + 1);
}

TEST_CASE("S2: delivered frames carry consecutive sequences") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  REQUIRE(frontend_abi_c_set_mode(app_mode_running) == linapple_ok);
  TestFixtures::run_until_frame_ready();
  REQUIRE(frontend_abi_c_video_is_frame_ready());

  SequenceRecorder recorder;
  REQUIRE(frontend_abi_c_register_video_cb(&recorder, record_frame_seq) ==
          linapple_ok);
  constexpr size_t delivered_frames = 5;
  for (size_t frame = 0; frame < delivered_frames; ++frame) {
    linapple_run_frame(linapple_get_frame_cycles());
  }
  REQUIRE(recorder.seqs.size() == delivered_frames);
  const uint64_t r0 = recorder.seqs[0];
  const std::vector<uint64_t> expected = {r0, r0 + 1, r0 + 2, r0 + 3, r0 + 4};
  CHECK(recorder.seqs == expected);
  CHECK(read_frame_seq() == r0 + 4);
}

TEST_CASE("S2: on_video_frame runs with the frame locked") {
  const FrontendAbiStateGuard guard;
  const TestFixtures::ScopedTestConfig cfg(
      TestFixtures::ScopedTestConfig::enhanced_2e_only());
  const TestFixtures::ScopedCore core(cfg);
  REQUIRE(frontend_abi_c_set_mode(app_mode_running) == linapple_ok);
  TestFixtures::run_until_frame_ready();
  REQUIRE(frontend_abi_c_video_is_frame_ready());

  DeliveryRace race;
  std::future<RaceContender> b = contend_during_delivery(race);
  REQUIRE(frontend_abi_c_register_video_cb(&race, race_descriptor_frame) ==
          linapple_ok);
  linapple_run_frame(linapple_get_frame_cycles());
  REQUIRE(b.wait_for(TestFixtures::contender_deadline) ==
          std::future_status::ready);
  const RaceContender contender = b.get();
  CHECK(contender.acquire_status == linapple_ok);
  CHECK(contender.acquired_stamp > race.callback_return_stamp);
}

TEST_CASE("S2: the debugger is available only in a debugger build") {
  const FrontendAbiStateGuard guard;
  CHECK(frontend_abi_c_debug_acquire_frame(nullptr) ==
        linapple_err_invalid_argument);
  CHECK_FALSE(frontend_abi_c_debug_read_text_screen(nullptr));
  frontend_abi_c_debug_set_enabled(false);
  CHECK_FALSE(frontend_abi_c_debug_is_enabled());

#if ENABLE_DEBUGGER
  CHECK(frontend_abi_c_debug_is_available());
  frontend_abi_c_debug_set_enabled(true);
  CHECK(frontend_abi_c_debug_is_enabled());

  const DebuggerSession debugger;
  LinappleFrameView view{};
  REQUIRE(frontend_abi_c_debug_acquire_frame(&view) == linapple_ok);
  CHECK(view.width == 560);
  CHECK(view.height == 384);
  CHECK(view.pitch_bytes == 2240);
  CHECK(frontend_abi_c_debug_release_frame() == linapple_ok);
  LinappleDebugTextScreen text{};
  CHECK(frontend_abi_c_debug_read_text_screen(&text));
#else
  CHECK_FALSE(frontend_abi_c_debug_is_available());
  frontend_abi_c_debug_set_enabled(true);
  CHECK_FALSE(frontend_abi_c_debug_is_enabled());

  LinappleFrameView view{};
  CHECK(frontend_abi_c_debug_acquire_frame(&view) == linapple_err_unsupported);
  CHECK(frontend_abi_c_debug_release_frame() == linapple_err_unsupported);
  LinappleDebugTextScreen text{};
  CHECK_FALSE(frontend_abi_c_debug_read_text_screen(&text));
#endif
}

TEST_CASE("Frontend C99 ABI config load, round-trip, and buffer sizing") {
  const TestFixtures::ScopedTempDir tmp;

  const std::string conf_path = tmp.path() + "/test_core.conf";
  CHECK(frontend_abi_c_config_load(nullptr) == linapple_err_invalid_argument);
  CHECK(frontend_abi_c_config_load(conf_path.c_str()) == linapple_err_io);

  std::ofstream(conf_path, std::ios::binary).close();
  CHECK(frontend_abi_c_config_load(conf_path.c_str()) == linapple_ok);

  // Invalid argument and missing key checks.
  CHECK(frontend_abi_c_config_set_string(nullptr, "k", "v") ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_config_set_string("s", nullptr, "v") ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_config_set_string("s", "k", nullptr) ==
        linapple_err_invalid_argument);
  CHECK(frontend_abi_c_config_get_int("s", "missing_int", nullptr) ==
        linapple_err_invalid_argument);

  int32_t missing_i = 0;
  CHECK(frontend_abi_c_config_get_int("Configuration", "NoSuchKeyXYZ",
                                      &missing_i) == linapple_err_not_found);
  bool missing_b = false;
  CHECK(frontend_abi_c_config_get_bool("Configuration", "NoSuchKeyXYZ",
                                       &missing_b) == linapple_err_not_found);

  // Set string, int, bool and verify in-memory readback + undersized buffer.
  CHECK(frontend_abi_c_config_set_string("Configuration", "AbiTestStr",
                                         "hello_abi") == linapple_ok);
  CHECK(frontend_abi_c_config_set_int("Configuration", "AbiTestInt", 42) ==
        linapple_ok);
  CHECK(frontend_abi_c_config_set_bool("Configuration", "AbiTestBool", true) ==
        linapple_ok);

  size_t required = 0;
  CHECK(frontend_abi_c_config_get_string("Configuration", "AbiTestStr", nullptr,
                                         0, &required) ==
        linapple_err_buffer_too_small);
  CHECK(required == 10U);  // "hello_abi" + NUL

  std::array<char, 4> tiny{};
  size_t tiny_req = 0;
  CHECK(frontend_abi_c_config_get_string("Configuration", "AbiTestStr",
                                         tiny.data(), tiny.size(), &tiny_req) ==
        linapple_err_buffer_too_small);
  CHECK(tiny_req == 10U);

  std::array<char, 32> str_buf{};
  size_t str_req = 0;
  CHECK(frontend_abi_c_config_get_string("Configuration", "AbiTestStr",
                                         str_buf.data(), str_buf.size(),
                                         &str_req) == linapple_ok);
  CHECK(std::string(str_buf.data()) == "hello_abi");
  CHECK(str_req == 10U);

  int32_t got_int = 0;
  CHECK(frontend_abi_c_config_get_int("Configuration", "AbiTestInt",
                                      &got_int) == linapple_ok);
  CHECK(got_int == 42);

  bool got_bool = false;
  CHECK(frontend_abi_c_config_get_bool("Configuration", "AbiTestBool",
                                       &got_bool) == linapple_ok);
  CHECK(got_bool);

  // Save and reload from disk to verify persistence.
  CHECK(frontend_abi_c_config_save() == linapple_ok);
  CHECK(frontend_abi_c_config_load(conf_path.c_str()) == linapple_ok);

  str_buf.fill('\0');
  CHECK(frontend_abi_c_config_get_string("Configuration", "AbiTestStr",
                                         str_buf.data(), str_buf.size(),
                                         nullptr) == linapple_ok);
  CHECK(std::string(str_buf.data()) == "hello_abi");

  got_int = 0;
  CHECK(frontend_abi_c_config_get_int("Configuration", "AbiTestInt",
                                      &got_int) == linapple_ok);
  CHECK(got_int == 42);

  got_bool = false;
  CHECK(frontend_abi_c_config_get_bool("Configuration", "AbiTestBool",
                                       &got_bool) == linapple_ok);
  CHECK(got_bool);
}
