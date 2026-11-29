/**
 *
 *  MaintenanceController.cpp
 *  Implementation of the maintenance status controller.
 *
 *  Endpoint:
 *    GET /maintenance/status – report whether a maintenance window is active
 *                              (bare JSON boolean, true while active).
 */

#include "vote-backend/controllers/MaintenanceController.hpp"

#include <drogon/HttpResponse.h>
#include <json/json.h>

#include <filesystem>
#include <string>

#include "vote-backend/utils/Config.hpp"

using namespace drogon;

const std::string& MaintenanceController::flag_file() {
  // Cached: the path comes from config.json, which is read once at startup.
  static const std::string path = load_maintenance_config().flag_file;
  return path;
}

bool MaintenanceController::is_active() {
  const std::string& path = flag_file();
  if (path.empty()) {
    return false;
  }
  // A missing file (or a missing parent directory) simply means "no
  // maintenance"; the error code overload keeps this from throwing.
  std::error_code ec;
  return std::filesystem::exists(path, ec) && !ec;
}

void MaintenanceController::get_status(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& cb) {
  (void)req;
  // The reverse proxy exempts this path from its own 503, so this answer is
  // what a client uses to discover the state. It reads the same flag the gate
  // uses, so the two can never disagree.
  Json::Value ret;
  ret = is_active();
  cb(HttpResponse::newHttpJsonResponse(ret));
}