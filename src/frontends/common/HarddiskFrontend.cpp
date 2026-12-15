// SPDX-License-Identifier: GPL-2.0-only
#include "frontends/common/HarddiskFrontend.h"

#include <cstdint>
#include <string>

#include "core/LinAppleCore.h"
#include "frontends/common/AppController.h"
#include "frontends/common/FrontendLog.h"
#include "frontends/common/StorageFrontend.h"

namespace {

constexpr int harddisk_drive_count = 2;

int card_slot = harddisk_frontend_no_card;

HarddiskErrorReporter error_reporter = nullptr;

auto is_drive_valid(int drive) -> bool {
  return drive >= 0 && drive < harddisk_drive_count;
}

auto report_result(int drive, const char* inserted_path,
                   LinappleStorageError error, bool record) -> int {
  if (record) {
    app_controller_save_harddisk_config(drive);
  }
  const int err_code = static_cast<int>(error);
  if (error == linapple_storage_err_none) {
    return err_code;
  }
  const char* message = harddisk_frontend_error_message(err_code);
  if (inserted_path != nullptr) {
    frontend_log::error("could not insert hard disk image '%s': %s\n",
                        inserted_path, message);
  } else {
    frontend_log::error("hard disk drive %d: %s\n", drive + 1, message);
  }
  if (error_reporter != nullptr) {
    error_reporter(drive, err_code, message);
  }
  return err_code;
}

auto insert(int drive, const char* path, bool write_protected, bool record)
    -> int {
  if (!is_drive_valid(drive) || path == nullptr) {
    return static_cast<int>(linapple_storage_err_io);
  }
  if (card_slot == harddisk_frontend_no_card) {
    frontend_log::error("hard disk drive %d: no hard disk is installed\n",
                        drive + 1);
    return harddisk_frontend_no_card;
  }
  // Copy before mount/save in case the caller passed a config buffer.
  const std::string inserted(path);
  const LinappleStorageError err = storage_frontend_mount(
      card_slot, storage_harddisk_id, static_cast<uint8_t>(drive),
      inserted.c_str(), write_protected);
  return report_result(drive, inserted.c_str(), err, record);
}

}  // namespace

auto harddisk_frontend_initialize() -> void {
  card_slot = linapple_peripheral_slot_of(storage_harddisk_id);
}

auto harddisk_frontend_slot() -> int { return card_slot; }

auto harddisk_frontend_insert(int drive, const char* path, bool write_protected)
    -> int {
  return insert(drive, path, write_protected, true);
}

auto harddisk_frontend_insert_for_run(int drive, const char* path) -> int {
  return insert(drive, path, false, false);
}

auto harddisk_frontend_eject(int drive) -> int {
  if (!is_drive_valid(drive)) {
    return static_cast<int>(linapple_storage_err_io);
  }
  if (card_slot == harddisk_frontend_no_card) {
    frontend_log::error("hard disk drive %d: no hard disk is installed\n",
                        drive + 1);
    return harddisk_frontend_no_card;
  }
  const LinappleStorageError err = storage_frontend_eject(
      card_slot, storage_harddisk_id, static_cast<uint8_t>(drive));
  return report_result(drive, nullptr, err, true);
}

auto harddisk_frontend_error_message(int error) -> const char* {
  switch (error) {
    case linapple_storage_err_none:
      return "no error";
    case linapple_storage_err_not_found:
      return "file not found or unreadable";
    case linapple_storage_err_io:
      return "could not open or read the image";
    case linapple_storage_err_write_protected:
      return "the image is read-only";
    case linapple_storage_err_unsupported_format:
      return "not a hard disk image: unsupported format or not a block image";
    case linapple_storage_err_corrupt:
      return "corrupt hard disk image";
    case harddisk_frontend_no_card:
      return "no hard disk is installed";
    default:
      return "unknown error";
  }
}

auto harddisk_frontend_set_error_reporter(HarddiskErrorReporter reporter)
    -> void {
  error_reporter = reporter;
}
