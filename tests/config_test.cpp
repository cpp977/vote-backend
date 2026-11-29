// Tests for the maintenance-window configuration loader.
//
// The loader is deliberately tiny: it reads `maintenance_flag_file` from
// config.json and defaults to an empty path, which keeps the in-process gate
// disabled. An empty path is what a deployment behind the nginx reverse proxy
// uses, since nginx answers 503 there and a second gate would be redundant.

#include "vote-backend/utils/Config.hpp"

#include <doctest/doctest.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

/// Writes a config.json containing [body] into a fresh temporary directory and
/// points VOTE_BACKEND_CONFPATH at it for the duration of the test.
class TempConfPath {
 public:
  explicit TempConfPath(const std::string& body) {
    dir_ = std::filesystem::temp_directory_path() /
           ("vote_maintenance_conf_" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir_);
    std::ofstream(dir_ / "config.json") << body;
    previous_ = std::getenv("VOTE_BACKEND_CONFPATH");
    setenv("VOTE_BACKEND_CONFPATH", dir_.c_str(), 1);
  }

  ~TempConfPath() {
    if (previous_ != nullptr) {
      setenv("VOTE_BACKEND_CONFPATH", previous_, 1);
    } else {
      unsetenv("VOTE_BACKEND_CONFPATH");
    }
    std::error_code ec;
    std::filesystem::remove_all(dir_, ec);
  }

  TempConfPath(const TempConfPath&) = delete;
  TempConfPath& operator=(const TempConfPath&) = delete;

 private:
  std::filesystem::path dir_;
  const char* previous_{nullptr};
};

}  // namespace

TEST_CASE("maintenance_flag_file is read from config.json") {
  TempConfPath conf(R"({"maintenance_flag_file": "/tmp/MAINTENANCE"})");
  CHECK(load_maintenance_config().flag_file == "/tmp/MAINTENANCE");
}

TEST_CASE("maintenance_flag_file defaults to empty when absent") {
  TempConfPath conf(R"({"age_bucket_size": 10})");
  CHECK(load_maintenance_config().flag_file.empty());
}

TEST_CASE("maintenance_flag_file defaults to empty without config.json") {
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() /
      ("vote_maintenance_conf_missing_" + std::to_string(::getpid()));
  std::filesystem::create_directories(dir);
  const char* previous = std::getenv("VOTE_BACKEND_CONFPATH");
  setenv("VOTE_BACKEND_CONFPATH", dir.c_str(), 1);

  CHECK(load_maintenance_config().flag_file.empty());

  if (previous != nullptr) {
    setenv("VOTE_BACKEND_CONFPATH", previous, 1);
  } else {
    unsetenv("VOTE_BACKEND_CONFPATH");
  }
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}