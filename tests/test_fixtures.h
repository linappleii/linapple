// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace TestFixtures {

/**
 * @brief Loads a configuration file into the Configuration singleton.
 *
 * Declared rather than defined because this header is also included by test
 * targets that deliberately do not link the core (test-fixtures,
 * test-audio-dumper). A fixture that never calls ScopedTestConfig::load()
 * never references this symbol.
 */
auto load_configuration_file(const std::string& path) -> bool;

inline auto get_fixture_path(const std::string& filename) -> std::string {
#ifdef TEST_FIXTURES_DIR
  std::string p = std::string(TEST_FIXTURES_DIR) + "/" + filename;
  if (access(p.c_str(), R_OK) == 0) {
    return p;
  }
#endif
#ifdef SOURCE_RES_DIR
  std::string path_res = std::string(SOURCE_RES_DIR) + "/" + filename;
  if (access(path_res.c_str(), R_OK) == 0) {
    return path_res;
  }
#endif
  return filename;
}

/**
 * @brief RAII ephemeral copy of a test disk fixture.
 *
 * Ensures test isolation by cloning the source disk template to a temporary
 * file and automatically unlinking it upon destruction.
 */
struct EphemeralDiskFixture {
  std::string temp_path;

  explicit EphemeralDiskFixture(const std::string& fixture_name) {
    std::string src_path = get_fixture_path(fixture_name);
    if (access(src_path.c_str(), R_OK) != 0) {
      throw std::runtime_error(
          "Source fixture template not found or not readable: " + fixture_name);
    }

    std::string ext;
    size_t dot_pos = fixture_name.find_last_of('.');
    if (dot_pos != std::string::npos) {
      ext = fixture_name.substr(dot_pos);
    }

    const char* tmpdir = getenv("TMPDIR");
    std::string base_dir =
        (tmpdir != nullptr && tmpdir[0] != '\0') ? tmpdir : "/tmp";
    if (base_dir.back() != '/') {
      base_dir += '/';
    }

    std::string pattern = base_dir + "linapple_test_XXXXXX" + ext;
    std::vector<char> template_buf(pattern.begin(), pattern.end());
    template_buf.push_back('\0');

    int fd = mkstemps(template_buf.data(), static_cast<int>(ext.length()));
    if (fd < 0) {
      throw std::runtime_error(
          "Failed to create temporary file for disk fixture: " + fixture_name);
    }
    ::close(fd);

    temp_path = template_buf.data();

    std::ifstream src(src_path, std::ios::binary);
    if (!src.is_open()) {
      cleanup();
      throw std::runtime_error("Failed to open source fixture template: " +
                               src_path);
    }

    std::ofstream dst(temp_path, std::ios::binary | std::ios::trunc);
    if (!dst.is_open()) {
      cleanup();
      throw std::runtime_error("Failed to open destination temp file: " +
                               temp_path);
    }

    if (src.peek() != std::ifstream::traits_type::eof()) {
      dst << src.rdbuf();
      if (!dst.good()) {
        cleanup();
        throw std::runtime_error("Failed to copy fixture content to: " +
                                 temp_path);
      }
    }
  }

  ~EphemeralDiskFixture() { cleanup(); }

  // Non-copyable (enforcing single ownership)
  EphemeralDiskFixture(const EphemeralDiskFixture&) = delete;
  auto operator=(const EphemeralDiskFixture&)
      -> EphemeralDiskFixture& = delete;

  // Move-constructible
  EphemeralDiskFixture(EphemeralDiskFixture&& other) noexcept
      : temp_path(std::move(other.temp_path)) {
    other.temp_path.clear();
  }

  // Move-assignable
  auto operator=(EphemeralDiskFixture&& other) noexcept
      -> EphemeralDiskFixture& {
    if (this != &other) {
      cleanup();
      temp_path = std::move(other.temp_path);
      other.temp_path.clear();
    }
    return *this;
  }

  auto path() const -> const std::string& { return temp_path; }
  auto c_str() const -> const char* { return temp_path.c_str(); }

  auto release() -> std::string {
    std::string p = std::move(temp_path);
    temp_path.clear();
    return p;
  }

  auto cleanup() -> void {
    if (!temp_path.empty()) {
      unlink(temp_path.c_str());
      temp_path.clear();
    }
  }

  EphemeralDiskFixture() = default;

  static auto create_blank(const std::string& filename, size_t size_bytes)
      -> EphemeralDiskFixture {
    std::string ext;
    size_t dot_pos = filename.find_last_of('.');
    if (dot_pos != std::string::npos) {
      ext = filename.substr(dot_pos);
    }

    const char* tmpdir = getenv("TMPDIR");
    std::string base_dir =
        (tmpdir != nullptr && tmpdir[0] != '\0') ? tmpdir : "/tmp";
    if (base_dir.back() != '/') {
      base_dir += '/';
    }

    std::string pattern = base_dir + "linapple_test_XXXXXX" + ext;
    std::vector<char> template_buf(pattern.begin(), pattern.end());
    template_buf.push_back('\0');

    int fd = mkstemps(template_buf.data(), static_cast<int>(ext.length()));
    if (fd < 0) {
      throw std::runtime_error(
          "Failed to create temporary file for blank disk fixture");
    }

    if (size_bytes > 0) {
      if (ftruncate(fd, static_cast<off_t>(size_bytes)) != 0) {
        ::close(fd);
        unlink(template_buf.data());
        throw std::runtime_error("Failed to set size for blank disk fixture");
      }
    }
    ::close(fd);

    EphemeralDiskFixture fixture;
    fixture.temp_path = template_buf.data();
    return fixture;
  }
};

struct DirCloser {
  auto operator()(DIR* dir) const -> void { closedir(dir); }
};

inline auto list_dir(const std::string& path) -> std::vector<std::string> {
  std::vector<std::string> names;
  const std::unique_ptr<DIR, DirCloser> dir(opendir(path.c_str()));
  if (!dir) {
    return names;
  }
  for (const dirent* entry = readdir(dir.get()); entry != nullptr;
       entry = readdir(dir.get())) {
    const std::string name = entry->d_name;
    if (name != "." && name != "..") {
      names.push_back(name);
    }
  }
  std::sort(names.begin(), names.end());
  return names;
}

inline auto create_ephemeral(const std::string& fixture_name)
    -> EphemeralDiskFixture {
  return EphemeralDiskFixture(fixture_name);
}

inline auto create_ephemeral_blank(const std::string& filename,
                                   size_t size_bytes)
    -> EphemeralDiskFixture {
  return EphemeralDiskFixture::create_blank(filename, size_bytes);
}

/**
 * @brief RAII scoped temporary file in /tmp.
 *
 * Creates a unique empty temporary file with an optional suffix and unlinks it
 * upon destruction.
 */
class ScopedTempFile {
 private:
  std::string path_;

 public:
  explicit ScopedTempFile(const std::string& ext = "") {
    const char* tmpdir = std::getenv("TMPDIR");
    std::string base_dir =
        (tmpdir != nullptr && tmpdir[0] != '\0') ? tmpdir : "/tmp";
    if (base_dir.back() != '/') {
      base_dir += '/';
    }

    std::string pattern = base_dir + "linapple_test_XXXXXX" + ext;
    std::vector<char> template_buf(pattern.begin(), pattern.end());
    template_buf.push_back('\0');

    int fd = mkstemps(template_buf.data(), static_cast<int>(ext.length()));
    if (fd >= 0) {
      ::close(fd);
      path_ = template_buf.data();
    }
  }

  ~ScopedTempFile() { unlink_file(); }

  ScopedTempFile(const ScopedTempFile&) = delete;
  auto operator=(const ScopedTempFile&) -> ScopedTempFile& = delete;

  ScopedTempFile(ScopedTempFile&& other) noexcept
      : path_(std::move(other.path_)) {
    other.path_.clear();
  }

  auto operator=(ScopedTempFile&& other) noexcept -> ScopedTempFile& {
    if (this != &other) {
      unlink_file();
      path_ = std::move(other.path_);
      other.path_.clear();
    }
    return *this;
  }

  auto path() const -> const std::string& { return path_; }
  auto c_str() const -> const char* { return path_.c_str(); }

  auto unlink_file() -> void {
    if (!path_.empty()) {
      unlink(path_.c_str());
      path_.clear();
    }
  }
};

/**
 * @brief RAII scoped temporary directory.
 *
 * Creates a unique empty temporary directory under TMPDIR or /tmp and
 * recursively removes all child files and subdirectories upon destruction.
 */
class ScopedTempDir {
 private:
  std::string path_;

  static auto remove_all(const std::string& dir_path) -> void {
    DIR* dir = opendir(dir_path.c_str());
    if (dir == nullptr) {
      return;
    }
    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr) {
      if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
        continue;
      }
      std::string child_path = dir_path + "/" + entry->d_name;
      struct stat st{};
      if (lstat(child_path.c_str(), &st) == 0) {
        if (S_ISDIR(st.st_mode)) {
          remove_all(child_path);
        } else {
          unlink(child_path.c_str());
        }
      }
    }
    closedir(dir);
    rmdir(dir_path.c_str());
  }

 public:
  explicit ScopedTempDir(
      const std::string& prefix = "linapple_browser_test_") {
    const char* tmpdir = std::getenv("TMPDIR");
    std::string base_dir =
        (tmpdir != nullptr && tmpdir[0] != '\0') ? tmpdir : "/tmp";
    if (base_dir.back() != '/') {
      base_dir += '/';
    }

    std::string pattern = base_dir + prefix + "XXXXXX";
    std::vector<char> template_buf(pattern.begin(), pattern.end());
    template_buf.push_back('\0');

    char* created_dir = mkdtemp(template_buf.data());
    if (created_dir == nullptr) {
      throw std::runtime_error("Failed to create temporary directory: " +
                               pattern);
    }
    path_ = created_dir;
  }

  ~ScopedTempDir() { cleanup(); }

  ScopedTempDir(const ScopedTempDir&) = delete;
  auto operator=(const ScopedTempDir&) -> ScopedTempDir& = delete;

  ScopedTempDir(ScopedTempDir&& other) noexcept
      : path_(std::move(other.path_)) {
    other.path_.clear();
  }

  auto operator=(ScopedTempDir&& other) noexcept -> ScopedTempDir& {
    if (this != &other) {
      cleanup();
      path_ = std::move(other.path_);
      other.path_.clear();
    }
    return *this;
  }

  auto path() const -> const std::string& { return path_; }
  auto c_str() const -> const char* { return path_.c_str(); }

  auto cleanup() -> void {
    if (!path_.empty()) {
      remove_all(path_);
      path_.clear();
    }
  }
};

class ScopedEnvVar {
 private:
  std::string name_;
  std::string previous_;
  bool had_previous_ = false;

 public:
  ScopedEnvVar(const char* name, const std::string& value) : name_(name) {
    const char* prev = std::getenv(name);
    had_previous_ = (prev != nullptr);
    if (had_previous_) {
      previous_ = prev;
    }
    ::setenv(name, value.c_str(), 1);
  }

  ~ScopedEnvVar() {
    if (had_previous_) {
      ::setenv(name_.c_str(), previous_.c_str(), 1);
    } else {
      ::unsetenv(name_.c_str());
    }
  }

  ScopedEnvVar(const ScopedEnvVar&) = delete;
  auto operator=(const ScopedEnvVar&) -> ScopedEnvVar& = delete;
  ScopedEnvVar(ScopedEnvVar&&) = delete;
  auto operator=(ScopedEnvVar&&) -> ScopedEnvVar& = delete;
};

/**
 * @brief RAII hermetic emulator configuration for a single test.
 *
 * Each test declares the machine it needs and nothing more. Without this, the
 * developer's own ~/.config/linapple/linapple.conf becomes the machine under
 * test, while CI — having none — gets the Registry defaults instead, which
 * put Mockingboards in slots 4 and 5, a Disk II in 6 and a Harddisk in 7.
 * The ambient file also decides the machine type, auto-mounts image paths
 * from the developer's filesystem, and sets disk turbo.
 *
 * The config is written into a temporary directory and the XDG variables are
 * pointed at it, so nothing under $HOME is read or created. Any slot the
 * description leaves blank is written as None.
 */
class ScopedTestConfig {
 public:
  // Not the A2TYPE_* enum; these are the config file's own integers.
  enum MachineType {
    machine_apple2 = 0,
    machine_apple2_plus = 1,
    machine_apple2e = 2,
    machine_apple2e_enhanced = 3
  };

  enum { slot_count = 7 };

  struct Entry {
    std::string section;
    std::string key;
    std::string value;
  };

  struct Description {
    int machine_type = machine_apple2e_enhanced;
    // Index 0 is Slot 1. An empty entry means None.
    std::array<std::string, slot_count> slots;
    std::vector<Entry> extras;
  };

  // An Enhanced //e with nothing in any slot: the internal speaker, keyboard
  // and joystick, and no card anywhere.
  static auto enhanced_2e_only() -> Description { return Description(); }

  // Disk turbo is stated rather than inherited from whatever config happens
  // to be on the machine running the suite.
  static auto disk_ii_only() -> Description {
    Description description;
    description.slots[5] = "Disk II";
    description.extras.push_back({"Configuration", "Disk Turbo", "1"});
    return description;
  }

  explicit ScopedTestConfig(const Description& description)
      : dir_("linapple_test_config_"),
        path_(dir_.path() + "/linapple.conf"),
        config_home_("XDG_CONFIG_HOME", dir_.path()),
        data_home_("XDG_DATA_HOME", dir_.path()),
        config_dirs_("XDG_CONFIG_DIRS", dir_.path()) {
    std::ofstream out(path_, std::ios::trunc);
    if (!out.is_open()) {
      throw std::runtime_error("Failed to write test configuration: " + path_);
    }

    out << "[Configuration]\n";
    out << "Computer Emulation = " << description.machine_type << "\n";
    // The US table, so no suite's typing depends on the host's locale.
    out << "Keyboard Type = 0\n";
    // A loaded file carries no Registry default, and without the shipped
    // plug's pull-downs a //e without its keyboard card would self-test at
    // every reset.
    out << "Joystick 0 = 2\n";
    out << "Joystick 1 = 0\n";

    out << "\n[Slots]\n";
    for (size_t i = 0; i < description.slots.size(); ++i) {
      const std::string& name = description.slots[i];
      out << "Slot " << (i + 1) << " = " << (name.empty() ? "None" : name)
          << "\n";
    }

    // Each extra repeats its own section header. The INI parser simply
    // switches the current section, so grouping is unnecessary.
    for (const Entry& entry : description.extras) {
      out << "\n[" << entry.section << "]\n"
          << entry.key << " = " << entry.value << "\n";
    }

    out.flush();
    if (!out.good()) {
      throw std::runtime_error("Failed to write test configuration: " + path_);
    }
  }

  ScopedTestConfig(const ScopedTestConfig&) = delete;
  auto operator=(const ScopedTestConfig&) -> ScopedTestConfig& = delete;
  ScopedTestConfig(ScopedTestConfig&&) = delete;
  auto operator=(ScopedTestConfig&&) -> ScopedTestConfig& = delete;

  auto path() const -> const std::string& { return path_; }
  auto c_str() const -> const char* { return path_.c_str(); }

  // For fixtures that populate the Configuration singleton themselves
  // rather than going through AppController.
  auto load() const -> bool { return load_configuration_file(path_); }

 private:
  ScopedTempDir dir_;
  std::string path_;
  ScopedEnvVar config_home_;
  ScopedEnvVar data_home_;
  ScopedEnvVar config_dirs_;
};

}  // namespace TestFixtures
