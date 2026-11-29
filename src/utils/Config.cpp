#include "vote-backend/utils/Config.hpp"

#include <cstdint>
#include <fstream>

#include "fmt/format.h"
#include "json/json.h"

AgeBucketConfig load_age_bucket_config() {
  AgeBucketConfig cfg;
  const char* conf_path_c = std::getenv("VOTE_BACKEND_CONFPATH");
  std::string config_path =
      conf_path_c ? std::string(conf_path_c) : "/etc/vote";

  Json::Value json_cfg;
  std::ifstream ifs(fmt::format("{}/config.json", config_path));
  if (ifs.is_open()) {
    ifs >> json_cfg;
    ifs.close();
  } else {
    // Fallback default
    json_cfg["age_bucket_size"] = 10;
  }

  cfg.bucket_size = 10;
  if (json_cfg.isMember("age_bucket_size")) {
    cfg.bucket_size = json_cfg["age_bucket_size"].asInt();
  }
  return cfg;
}

StatsConfig load_stats_config() {
  StatsConfig cfg;
  const char* conf_path_c = std::getenv("VOTE_BACKEND_CONFPATH");
  std::string config_path =
      conf_path_c ? std::string(conf_path_c) : "/etc/vote";

  Json::Value json_cfg;
  std::ifstream ifs(fmt::format("{}/config.json", config_path));
  if (ifs.is_open()) {
    ifs >> json_cfg;
    ifs.close();
  }

  // Fallback default
  cfg.min_answers = 5;
  if (json_cfg.isMember("stats_min_answers")) {
    cfg.min_answers = json_cfg["stats_min_answers"].asInt();
  }
  return cfg;
}

CORSConfig load_cors_config() {
  CORSConfig cfg;
  const char* conf_path_c = std::getenv("VOTE_BACKEND_CONFPATH");
  std::string config_path =
      conf_path_c ? std::string(conf_path_c) : "/etc/vote";

  Json::Value json_cfg;
  std::ifstream ifs(fmt::format("{}/config.json", config_path));
  if (ifs.is_open()) {
    ifs >> json_cfg;
    ifs.close();
  } else {
    // Fallback defaults
    json_cfg["allowed_origin"] = "";
  }

  cfg.allowed_origin = json_cfg["allowed_origin"].asString();
  return cfg;
}

HMACConfig load_hmac_config() {
  HMACConfig cfg;
  const char* conf_path_c = std::getenv("VOTE_BACKEND_CONFPATH");
  std::string config_path =
      conf_path_c ? std::string(conf_path_c) : "/etc/vote";

  Json::Value json_cfg;
  std::ifstream ifs(fmt::format("{}/config.json", config_path));
  if (ifs.is_open()) {
    ifs >> json_cfg;
    ifs.close();
  } else {
    // Fallback defaults
    json_cfg["hmac_key_version"] = 1;
  }

  cfg.hmac_key_version =
      static_cast<int16_t>(json_cfg["hmac_key_version"].asInt());
  return cfg;
}

MaintenanceConfig load_maintenance_config() {
  MaintenanceConfig cfg;
  const char* conf_path_c = std::getenv("VOTE_BACKEND_CONFPATH");
  std::string config_path =
      conf_path_c ? std::string(conf_path_c) : "/etc/vote";

  Json::Value json_cfg;
  std::ifstream ifs(fmt::format("{}/config.json", config_path));
  if (ifs.is_open()) {
    ifs >> json_cfg;
    ifs.close();
  }

  // Empty by default: the gate stays off unless a flag file is configured, so
  // a deployment whose 503 comes from the reverse proxy is unaffected.
  cfg.flag_file = "";
  if (json_cfg.isMember("maintenance_flag_file")) {
    cfg.flag_file = json_cfg["maintenance_flag_file"].asString();
  }
  return cfg;
}
