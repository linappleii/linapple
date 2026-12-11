// SPDX-License-Identifier: GPL-2.0-only
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "apple2/peripherals/Peripheral_Storage.h"
#include "apple2/peripherals/Peripheral_Types.h"
#include "core/LinAppleCore.h"
#include "frontends/common/StorageFrontend.h"

namespace {

struct TempDirGuard {
  std::string path;

  TempDirGuard() {
    std::string tmpl = "/tmp/linapple_storage_test_XXXXXX";
    char* created = mkdtemp(&tmpl[0]);
    if (created != nullptr) {
      path = created;
    }
  }

  TempDirGuard(const TempDirGuard&) = delete;
  auto operator=(const TempDirGuard&) -> TempDirGuard& = delete;
  TempDirGuard(TempDirGuard&&) = delete;
  auto operator=(TempDirGuard&&) -> TempDirGuard& = delete;

  ~TempDirGuard() {
    if (!path.empty()) {
      const std::string cmd = "rm -rf '" + path + "'";
      (void)std::system(cmd.c_str());
    }
  }
};

struct CoreSessionGuard {
  CoreSessionGuard() {
    linapple_request_card_for_run("linapple.harddisk");
    linapple_init();
  }

  CoreSessionGuard(const CoreSessionGuard&) = delete;
  auto operator=(const CoreSessionGuard&) -> CoreSessionGuard& = delete;
  CoreSessionGuard(CoreSessionGuard&&) = delete;
  auto operator=(CoreSessionGuard&&) -> CoreSessionGuard& = delete;

  ~CoreSessionGuard() { linapple_shutdown(); }
};

auto create_blank_po_file(const std::string& path) -> bool {
  constexpr size_t prodos_140k_size = 143360;
  FILE* f = std::fopen(path.c_str(), "wb");
  if (f == nullptr) {
    return false;
  }
  const std::vector<uint8_t> zeros(prodos_140k_size, 0);
  const size_t written = std::fwrite(zeros.data(), 1, zeros.size(), f);
  std::fclose(f);
  return written == zeros.size();
}

}  // namespace

TEST_CASE("Generic Media/Storage interface discovers Disk II and Harddisk") {
  const CoreSessionGuard session;

  const auto controllers = storage_frontend_list_controllers();
  CHECK(controllers.size() >= 2U);

  const auto find_by_id = [&](const char* id) -> const StorageControllerEntry* {
    for (const auto& entry : controllers) {
      if (entry.peripheral_id == id) {
        return &entry;
      }
    }
    return nullptr;
  };

  const StorageControllerEntry* disk = find_by_id("linapple.disk_II");
  REQUIRE(disk != nullptr);
  CHECK(disk->unit_count == 2U);
  CHECK(disk->controller_label == "Disk II");
  CHECK_FALSE(disk->supported_extensions.empty());
  CHECK(disk->capabilities == static_cast<uint32_t>(storage_cap_removable |
                                                    storage_cap_write_protect |
                                                    storage_cap_swap_units |
                                                    storage_cap_create_blank));

  PeripheralStorageInfo disk_info{};
  size_t disk_info_size = sizeof(disk_info);
  CHECK(peripheral_query_by_id(disk->slot, "linapple.disk_II",
                               PERIPHERAL_QUERY_STORAGE_INFO, &disk_info,
                               &disk_info_size) == peripheral_ok);
  CHECK(disk_info.abi_version == peripheral_storage_abi_version);

  const StorageControllerEntry* hd = find_by_id("linapple.harddisk");
  REQUIRE(hd != nullptr);
  CHECK(hd->unit_count == 2U);
  CHECK(hd->controller_label == "Harddisk");
  CHECK_FALSE(hd->supported_extensions.empty());
  CHECK(hd->capabilities == static_cast<uint32_t>(storage_cap_write_protect));

  PeripheralStorageInfo hd_info{};
  size_t hd_info_size = sizeof(hd_info);
  CHECK(peripheral_query_by_id(hd->slot, "linapple.harddisk",
                               PERIPHERAL_QUERY_STORAGE_INFO, &hd_info,
                               &hd_info_size) == peripheral_ok);
  CHECK(hd_info.abi_version == peripheral_storage_abi_version);

  // Non-storage peripheral (speaker) is excluded and rejects storage queries.
  CHECK(find_by_id("linapple.speaker") == nullptr);
  PeripheralStorageInfo spk_info{};
  size_t spk_size = sizeof(spk_info);
  CHECK(peripheral_query_by_id(0, "linapple.speaker",
                               PERIPHERAL_QUERY_STORAGE_INFO, &spk_info,
                               &spk_size) != peripheral_ok);
}

TEST_CASE(
    "Disk II supports create, mount, protect, swap, and eject via generic "
    "Storage ABI") {
  const TempDirGuard tmp;
  REQUIRE_FALSE(tmp.path.empty());
  const CoreSessionGuard session;

  const int slot = linapple_peripheral_slot_of("linapple.disk_II");
  REQUIRE(slot >= 1);

  const auto formats =
      storage_frontend_creatable_formats(slot, "linapple.disk_II");
  REQUIRE_FALSE(formats.empty());

  const std::string img_path = tmp.path + "/blank.dsk";
  CHECK(storage_frontend_create_image(
      slot, "linapple.disk_II", formats.front().c_str(), img_path.c_str()));

  CHECK(storage_frontend_mount(slot, "linapple.disk_II", 0, img_path.c_str(),
                               false));
  PeripheralStorageUnitStatus unit0{};
  CHECK(storage_frontend_query_unit(slot, "linapple.disk_II", 0, &unit0));
  CHECK(unit0.loaded == 1);
  CHECK(unit0.write_protected == 0);
  CHECK(unit0.last_error == storage_err_none);
  CHECK(std::string(unit0.full_path) == img_path);

  CHECK(storage_frontend_set_protect(slot, "linapple.disk_II", 0, true));
  CHECK(storage_frontend_query_unit(slot, "linapple.disk_II", 0, &unit0));
  CHECK(unit0.write_protected == 1);

  CHECK(storage_frontend_swap_units(slot, "linapple.disk_II", 0, 1));
  PeripheralStorageUnitStatus unit1{};
  CHECK(storage_frontend_query_unit(slot, "linapple.disk_II", 0, &unit0));
  CHECK(storage_frontend_query_unit(slot, "linapple.disk_II", 1, &unit1));
  CHECK(unit0.loaded == 0);
  CHECK(unit1.loaded == 1);
  CHECK(std::string(unit1.full_path) == img_path);

  CHECK(storage_frontend_eject(slot, "linapple.disk_II", 1));
  CHECK(storage_frontend_query_unit(slot, "linapple.disk_II", 1, &unit1));
  CHECK(unit1.loaded == 0);
}

TEST_CASE(
    "Harddisk supports mount, protect, eject, and ignores unsupported swap") {
  const TempDirGuard tmp;
  REQUIRE_FALSE(tmp.path.empty());
  const CoreSessionGuard session;

  const int slot = linapple_peripheral_slot_of("linapple.harddisk");
  REQUIRE(slot >= 1);

  CHECK(storage_frontend_creatable_formats(slot, "linapple.harddisk").empty());

  const std::string hd_path = tmp.path + "/volume.po";
  REQUIRE(create_blank_po_file(hd_path));

  CHECK(storage_frontend_mount(slot, "linapple.harddisk", 0, hd_path.c_str(),
                               false));
  PeripheralStorageUnitStatus unit0{};
  CHECK(storage_frontend_query_unit(slot, "linapple.harddisk", 0, &unit0));
  CHECK(unit0.loaded == 1);
  CHECK(unit0.write_protected == 0);
  CHECK(unit0.last_error == storage_err_none);
  CHECK(std::string(unit0.full_path) == hd_path);

  CHECK(storage_frontend_set_protect(slot, "linapple.harddisk", 0, true));
  CHECK(storage_frontend_query_unit(slot, "linapple.harddisk", 0, &unit0));
  CHECK(unit0.write_protected == 1);

  // Swap is unsupported on Harddisk: state must remain intact after flush.
  storage_frontend_swap_units(slot, "linapple.harddisk", 0, 1);
  PeripheralStorageUnitStatus unit1{};
  CHECK(storage_frontend_query_unit(slot, "linapple.harddisk", 0, &unit0));
  CHECK(storage_frontend_query_unit(slot, "linapple.harddisk", 1, &unit1));
  CHECK(unit0.loaded == 1);
  CHECK(std::string(unit0.full_path) == hd_path);
  CHECK(unit1.loaded == 0);

  CHECK(storage_frontend_eject(slot, "linapple.harddisk", 0));
  CHECK(storage_frontend_query_unit(slot, "linapple.harddisk", 0, &unit0));
  CHECK(unit0.loaded == 0);
}

TEST_CASE("Generic Storage ABI defensive boundary and error handling") {
  const CoreSessionGuard session;
  const int disk_slot = linapple_peripheral_slot_of("linapple.disk_II");
  REQUIRE(disk_slot >= 1);

  // Two-pass size queries.
  size_t req_info_size = 0;
  CHECK(peripheral_query_by_id(disk_slot, "linapple.disk_II",
                               PERIPHERAL_QUERY_STORAGE_INFO, nullptr,
                               &req_info_size) == peripheral_ok);
  CHECK(req_info_size == sizeof(PeripheralStorageInfo));

  size_t req_unit_size = 0;
  CHECK(peripheral_query_by_id(disk_slot, "linapple.disk_II",
                               PERIPHERAL_QUERY_STORAGE_UNIT, nullptr,
                               &req_unit_size) == peripheral_ok);
  CHECK(req_unit_size == sizeof(PeripheralStorageUnitStatus));

  // Undersized output buffers fail and report required size.
  PeripheralStorageInfo info{};
  size_t small_info = 1;
  CHECK(peripheral_query_by_id(disk_slot, "linapple.disk_II",
                               PERIPHERAL_QUERY_STORAGE_INFO, &info,
                               &small_info) == peripheral_error);
  CHECK(small_info == sizeof(PeripheralStorageInfo));

  PeripheralStorageUnitStatus unit{};
  size_t small_unit = 1;
  CHECK(peripheral_query_by_id(disk_slot, "linapple.disk_II",
                               PERIPHERAL_QUERY_STORAGE_UNIT, &unit,
                               &small_unit) == peripheral_error);
  CHECK(small_unit == sizeof(PeripheralStorageUnitStatus));

  // Out-of-range unit index and format index fail cleanly.
  CHECK_FALSE(
      storage_frontend_query_unit(disk_slot, "linapple.disk_II", 2, &unit));
  CHECK_FALSE(
      storage_frontend_query_unit(disk_slot, "linapple.disk_II", 99, &unit));

  PeripheralStorageFormatInfo fmt{};
  fmt.index = 999;
  size_t fmt_size = sizeof(fmt);
  CHECK(peripheral_query_by_id(disk_slot, "linapple.disk_II",
                               PERIPHERAL_QUERY_STORAGE_FORMAT_INFO, &fmt,
                               &fmt_size) == peripheral_error);

  // Missing image reports storage_err_not_found.
  CHECK(storage_frontend_mount(disk_slot, "linapple.disk_II", 0,
                               "/tmp/linapple_nonexistent_storage_image.dsk",
                               false));
  CHECK(storage_frontend_query_unit(disk_slot, "linapple.disk_II", 0, &unit));
  CHECK(unit.loaded == 0);
  CHECK(unit.last_error == storage_err_not_found);

  // Null/empty wrapper guards.
  CHECK_FALSE(storage_frontend_query_unit(disk_slot, nullptr, 0, &unit));
  CHECK_FALSE(
      storage_frontend_query_unit(disk_slot, "linapple.disk_II", 0, nullptr));
  CHECK_FALSE(storage_frontend_mount(disk_slot, nullptr, 0, "a.dsk", false));
  CHECK_FALSE(
      storage_frontend_mount(disk_slot, "linapple.disk_II", 0, nullptr, false));
  CHECK_FALSE(
      storage_frontend_mount(disk_slot, "linapple.disk_II", 0, "", false));
  CHECK_FALSE(storage_frontend_eject(disk_slot, nullptr, 0));
  CHECK_FALSE(storage_frontend_set_protect(disk_slot, nullptr, 0, true));
  CHECK_FALSE(storage_frontend_swap_units(disk_slot, nullptr, 0, 1));
  CHECK_FALSE(
      storage_frontend_create_image(disk_slot, nullptr, "DO", "/tmp/x.dsk"));
  CHECK_FALSE(storage_frontend_create_image(disk_slot, "linapple.disk_II", "",
                                            "/tmp/x.dsk"));

  // Error message strings for all enum values and unknown code.
  for (int e = storage_err_none; e <= storage_err_unsupported; ++e) {
    const char* msg = storage_error_message(static_cast<StorageError>(e));
    CHECK(msg != nullptr);
    CHECK(msg[0] != '\0');
  }
  const char* unknown_msg =
      storage_error_message(static_cast<StorageError>(999));
  CHECK(unknown_msg != nullptr);
  CHECK(unknown_msg[0] != '\0');
}
