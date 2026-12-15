// SPDX-License-Identifier: GPL-2.0-only
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>

#include "apple2/peripherals/Peripheral.h"
#include "apple2/peripherals/Peripheral_Storage.h"
#include "apple2/peripherals/Peripheral_Types.h"
#include "core/LinAppleCore.h"
#include "doctest.h"
#include "frontends/common/StorageFrontend.h"
#include "test_fixtures.h"
#include "test_fixtures_core.h"

// Seam 2: the frontends/common storage wrappers over the Frontend-Core bridge.

using TestFixtures::ScopedCore;
using TestFixtures::ScopedTempDir;
using TestFixtures::ScopedTestConfig;

namespace {

// Every unit a wrapper takes is one type, so a caller iterating units never
// narrows between calls.
using StorageUnit = uint8_t;
static_assert(std::is_same<decltype(&storage_frontend_query_unit),
                           bool (*)(int, const char*, StorageUnit,
                                    LinappleStorageUnitStatus*)>::value,
              "query_unit takes a StorageUnit");
static_assert(
    std::is_same<decltype(&storage_frontend_mount),
                 LinappleStorageError (*)(int, const char*, StorageUnit,
                                          const char*, bool)>::value,
    "mount takes a StorageUnit");
static_assert(std::is_same<decltype(&storage_frontend_eject),
                           LinappleStorageError (*)(int, const char*,
                                                    StorageUnit)>::value,
              "eject takes a StorageUnit");
static_assert(std::is_same<decltype(&storage_frontend_set_protect),
                           LinappleStorageError (*)(int, const char*,
                                                    StorageUnit, bool)>::value,
              "set_protect takes a StorageUnit");
static_assert(
    std::is_same<decltype(&storage_frontend_swap_units),
                 LinappleStorageError (*)(int, const char*, StorageUnit,
                                          StorageUnit)>::value,
    "swap_units takes StorageUnits");

constexpr int disk_slot = 6;
constexpr int harddisk_slot = 7;
constexpr size_t prodos_140k_size = 143360;

auto disk_and_harddisk() -> ScopedTestConfig::Description {
  ScopedTestConfig::Description description = ScopedTestConfig::disk_ii_only();
  description.slots[harddisk_slot - 1] = "Harddisk";
  return description;
}

auto find_controller(const char* id) -> StorageControllerEntry {
  for (const auto& entry : storage_frontend_list_controllers()) {
    if (entry.peripheral_id == id) {
      return entry;
    }
  }
  return StorageControllerEntry{};
}

}  // namespace

TEST_CASE("Generic Media/Storage interface discovers Disk II and Harddisk") {
  const ScopedTestConfig cfg(disk_and_harddisk());
  const ScopedCore core(cfg);

  const StorageControllerEntry disk = find_controller("linapple.disk_II");
  CHECK(disk.slot == disk_slot);
  CHECK(disk.unit_count == 2U);
  CHECK(disk.controller_label == "Disk II");
  CHECK_FALSE(disk.supported_extensions.empty());
  CHECK(disk.capabilities == static_cast<uint32_t>(storage_cap_removable |
                                                   storage_cap_write_protect |
                                                   storage_cap_swap_units |
                                                   storage_cap_create_blank));

  const StorageControllerEntry hd = find_controller("linapple.harddisk");
  CHECK(hd.slot == harddisk_slot);
  CHECK(hd.unit_count == 2U);
  CHECK(hd.controller_label == "Harddisk");
  CHECK_FALSE(hd.supported_extensions.empty());
  CHECK(hd.capabilities == static_cast<uint32_t>(storage_cap_removable |
                                                 storage_cap_write_protect));

  CHECK(find_controller("linapple.speaker").peripheral_id.empty());
  PeripheralStorageInfo spk_info{};
  size_t spk_size = sizeof(spk_info);
  CHECK(peripheral_query_by_id(0, "linapple.speaker",
                               PERIPHERAL_QUERY_STORAGE_INFO, &spk_info,
                               &spk_size) != peripheral_ok);
}

TEST_CASE(
    "Disk II supports create, mount, protect, swap, and eject via generic "
    "Storage ABI") {
  const ScopedTempDir tmp("linapple_storage_test_");
  const ScopedTestConfig cfg(disk_and_harddisk());
  const ScopedCore core(cfg);

  const std::string img_path = tmp.path() + "/blank.dsk";
  CHECK(storage_frontend_create_image(disk_slot, "linapple.disk_II",
                                      "DOS Order", img_path.c_str()) ==
        linapple_storage_err_none);
  CHECK(access(img_path.c_str(), F_OK) == 0);

  CHECK(storage_frontend_mount(disk_slot, "linapple.disk_II", 0,
                               img_path.c_str(),
                               false) == linapple_storage_err_none);
  LinappleStorageUnitStatus unit0{};
  CHECK(storage_frontend_query_unit(disk_slot, "linapple.disk_II", 0, &unit0));
  CHECK(unit0.loaded == 1);
  CHECK(unit0.write_protected == 0);
  CHECK(unit0.last_error == linapple_storage_err_none);
  CHECK(std::string(unit0.full_path) == img_path);

  CHECK(storage_frontend_set_protect(disk_slot, "linapple.disk_II", 0, true) ==
        linapple_storage_err_none);
  CHECK(storage_frontend_query_unit(disk_slot, "linapple.disk_II", 0, &unit0));
  CHECK(unit0.write_protected == 1);

  CHECK(storage_frontend_swap_units(disk_slot, "linapple.disk_II", 0, 1) ==
        linapple_storage_err_none);
  LinappleStorageUnitStatus unit1{};
  CHECK(storage_frontend_query_unit(disk_slot, "linapple.disk_II", 0, &unit0));
  CHECK(storage_frontend_query_unit(disk_slot, "linapple.disk_II", 1, &unit1));
  CHECK(unit0.loaded == 0);
  CHECK(unit1.loaded == 1);
  CHECK(std::string(unit1.full_path) == img_path);

  CHECK(storage_frontend_eject(disk_slot, "linapple.disk_II", 1) ==
        linapple_storage_err_none);
  CHECK(storage_frontend_query_unit(disk_slot, "linapple.disk_II", 1, &unit1));
  CHECK(unit1.loaded == 0);
}

TEST_CASE("Mounting reports the card's own result") {
  const ScopedTempDir tmp("linapple_storage_test_");
  const ScopedTestConfig cfg(disk_and_harddisk());
  const ScopedCore core(cfg);

  SUBCASE("a missing image is not found") {
    const std::string missing = tmp.path() + "/missing.dsk";
    CHECK(storage_frontend_mount(disk_slot, "linapple.disk_II", 0,
                                 missing.c_str(),
                                 false) == linapple_storage_err_not_found);
  }

  SUBCASE("a real image mounts") {
    const auto image = TestFixtures::create_ephemeral("minimal-dos33.dsk");
    CHECK(storage_frontend_mount(disk_slot, "linapple.disk_II", 0,
                                 image.c_str(),
                                 false) == linapple_storage_err_none);
  }
}

TEST_CASE(
    "Harddisk supports mount, protect, eject, and refuses swap and create") {
  const ScopedTempDir tmp("linapple_storage_test_");
  const ScopedTestConfig cfg(disk_and_harddisk());
  const ScopedCore core(cfg);

  CHECK(storage_frontend_creatable_formats(harddisk_slot, "linapple.harddisk")
            .empty());
  const std::string new_volume = tmp.path() + "/new.po";
  CHECK(storage_frontend_create_image(harddisk_slot, "linapple.harddisk",
                                      "ProDOS Order", new_volume.c_str()) ==
        linapple_storage_err_unsupported);
  CHECK(access(new_volume.c_str(), F_OK) != 0);

  const auto volume =
      TestFixtures::create_ephemeral_blank("volume.po", prodos_140k_size);

  CHECK(storage_frontend_mount(harddisk_slot, "linapple.harddisk", 0,
                               volume.c_str(),
                               false) == linapple_storage_err_none);
  LinappleStorageUnitStatus unit0{};
  CHECK(storage_frontend_query_unit(harddisk_slot, "linapple.harddisk", 0,
                                    &unit0));
  CHECK(unit0.loaded == 1);
  CHECK(unit0.write_protected == 0);
  CHECK(unit0.last_error == linapple_storage_err_none);
  CHECK(std::string(unit0.full_path) == volume.path());

  CHECK(storage_frontend_set_protect(harddisk_slot, "linapple.harddisk", 0,
                                     true) == linapple_storage_err_none);
  CHECK(storage_frontend_query_unit(harddisk_slot, "linapple.harddisk", 0,
                                    &unit0));
  CHECK(unit0.write_protected == 1);

  CHECK(storage_frontend_swap_units(harddisk_slot, "linapple.harddisk", 0, 1) ==
        linapple_storage_err_unsupported);
  LinappleStorageUnitStatus unit1{};
  CHECK(storage_frontend_query_unit(harddisk_slot, "linapple.harddisk", 0,
                                    &unit0));
  CHECK(storage_frontend_query_unit(harddisk_slot, "linapple.harddisk", 1,
                                    &unit1));
  CHECK(unit0.loaded == 1);
  CHECK(std::string(unit0.full_path) == volume.path());
  CHECK(unit1.loaded == 0);
  CHECK(std::string(unit1.full_path).empty());

  CHECK(storage_frontend_eject(harddisk_slot, "linapple.harddisk", 0) ==
        linapple_storage_err_none);
  CHECK(storage_frontend_query_unit(harddisk_slot, "linapple.harddisk", 0,
                                    &unit0));
  CHECK(unit0.loaded == 0);
}

TEST_CASE("Generic Storage ABI defensive boundary and error handling") {
  const ScopedTempDir tmp("linapple_storage_test_");
  const ScopedTestConfig cfg(disk_and_harddisk());
  const ScopedCore core(cfg);
  const std::string new_image = tmp.path() + "/x.dsk";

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

  LinappleStorageUnitStatus abi_unit{};
  CHECK_FALSE(
      storage_frontend_query_unit(disk_slot, "linapple.disk_II", 2, &abi_unit));
  CHECK_FALSE(storage_frontend_query_unit(disk_slot, "linapple.disk_II", 99,
                                          &abi_unit));

  PeripheralStorageFormatInfo fmt{};
  fmt.index = 999;
  size_t fmt_size = sizeof(fmt);
  CHECK(peripheral_query_by_id(disk_slot, "linapple.disk_II",
                               PERIPHERAL_QUERY_STORAGE_FORMAT_INFO, &fmt,
                               &fmt_size) == peripheral_error);

  const std::string missing = tmp.path() + "/missing.dsk";
  CHECK(storage_frontend_mount(disk_slot, "linapple.disk_II", 0,
                               missing.c_str(),
                               false) == linapple_storage_err_not_found);
  CHECK(
      storage_frontend_query_unit(disk_slot, "linapple.disk_II", 0, &abi_unit));
  CHECK(abi_unit.loaded == 0);
  CHECK(abi_unit.last_error == linapple_storage_err_not_found);

  CHECK_FALSE(storage_frontend_query_unit(disk_slot, nullptr, 0, &abi_unit));
  CHECK_FALSE(
      storage_frontend_query_unit(disk_slot, "linapple.disk_II", 0, nullptr));
  CHECK(storage_frontend_mount(disk_slot, nullptr, 0, missing.c_str(), false) ==
        linapple_storage_err_invalid_argument);
  CHECK(storage_frontend_mount(disk_slot, "linapple.disk_II", 0, nullptr,
                               false) == linapple_storage_err_invalid_argument);
  CHECK(storage_frontend_mount(disk_slot, "linapple.disk_II", 0, "", false) ==
        linapple_storage_err_invalid_argument);
  CHECK(storage_frontend_mount(disk_slot, "linapple.disk_II", 2,
                               missing.c_str(),
                               false) == linapple_storage_err_invalid_argument);
  CHECK(storage_frontend_eject(disk_slot, nullptr, 0) ==
        linapple_storage_err_invalid_argument);
  CHECK(storage_frontend_eject(disk_slot, "linapple.disk_II", 2) ==
        linapple_storage_err_invalid_argument);
  CHECK(storage_frontend_set_protect(disk_slot, nullptr, 0, true) ==
        linapple_storage_err_invalid_argument);
  CHECK(storage_frontend_swap_units(disk_slot, nullptr, 0, 1) ==
        linapple_storage_err_invalid_argument);
  CHECK(storage_frontend_swap_units(disk_slot, "linapple.disk_II", 0, 0) ==
        linapple_storage_err_invalid_argument);
  CHECK(storage_frontend_create_image(disk_slot, nullptr, "DOS Order",
                                      new_image.c_str()) ==
        linapple_storage_err_invalid_argument);
  CHECK(storage_frontend_create_image(disk_slot, "linapple.disk_II", "",
                                      new_image.c_str()) ==
        linapple_storage_err_unsupported_format);
  CHECK(access(new_image.c_str(), F_OK) != 0);
  CHECK(storage_frontend_mount(0, "linapple.speaker", 0, missing.c_str(),
                               false) == linapple_storage_err_invalid_argument);
  CHECK(storage_frontend_mount(0, "linapple.joystick", 0, missing.c_str(),
                               false) == linapple_storage_err_unsupported);
}

TEST_CASE("storage_error_message names every StorageError") {
  CHECK(std::string(storage_error_message(storage_err_none)) == "OK");
  CHECK(std::string(storage_error_message(storage_err_not_found)) ==
        "Image file not found");
  CHECK(std::string(storage_error_message(storage_err_unsupported)) ==
        "Unsupported operation");
}
