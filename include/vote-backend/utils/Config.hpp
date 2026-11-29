#include <cstdint>
#include <string>

struct CORSConfig {
  std::string allowed_origin{};
};

CORSConfig load_cors_config();

struct HMACConfig {
  int16_t hmac_key_version{};
};

HMACConfig load_hmac_config();

/// Configuration for normalizing `birth_year` tags into anonymized age-range
/// buckets (e.g. "25-34") inside the answer-submission endpoint.
struct AgeBucketConfig {
  /// Width of each bucket in years (default 10).
  int bucket_size{};
};

AgeBucketConfig load_age_bucket_config();

/// Configuration for the stats endpoint: aggregated results are only returned
/// when at least `min_answers` matching answers exist (privacy threshold).
struct StatsConfig {
  /// Minimum number of matching answers required to return statistics
  /// (default 5).
  int min_answers{};
};

StatsConfig load_stats_config();

/// Configuration for the maintenance window gate.
///
/// The gate is driven by the existence of a flag file, which lets an operator
/// open and close a maintenance window without restarting the backend. The
/// reverse proxy (nginx) implements the same check for the deployments that
/// have one; this is the in-process equivalent for deployments that do not.
struct MaintenanceConfig {
  /// Path of the flag file. Empty when the gate is disabled, which is the
  /// default: a deployment behind nginx leaves it unset so only one component
  /// answers 503.
  std::string flag_file{};
};

MaintenanceConfig load_maintenance_config();
