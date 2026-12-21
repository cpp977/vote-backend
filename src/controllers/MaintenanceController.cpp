/**
 *
 *  MaintenanceController.cpp
 *  Implementation of the maintenance controllers.
 *
 *  Public:
 *    GET /maintenance/status    – bare JSON boolean, true while gated
 *    GET /maintenance/schedule  – current or next announced window, or null
 *
 *  Super admin:
 *    GET    /admin/maintenance      – upcoming and current windows
 *    POST   /admin/maintenance      – announce a window
 *    PATCH  /admin/maintenance/{1}  – correct a window
 *    DELETE /admin/maintenance/{1}  – cancel a window (soft)
 */

#include "vote-backend/controllers/MaintenanceController.hpp"

#include <drogon/HttpAppFramework.h>
#include <drogon/HttpResponse.h>
#include <drogon/orm/DbClient.h>
#include <drogon/orm/Exception.h>
#include <fmt/format.h>
#include <json/json.h>
#include <trantor/utils/Logger.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include "vote-backend/utils/Config.hpp"
#include "vote-backend/utils/ErrorResponse.hpp"

using namespace drogon;
using drogon::orm::DrogonDbException;
using drogon::orm::Result;

namespace {

/// Column list shared by every query here. The timestamps are rendered as
/// RFC 3339 in UTC so a client can parse them with DateTime.parse without
/// having to understand the server's DateStyle.
constexpr const char* kWindowColumns =
    "id, "
    "to_char(starts_at AT TIME ZONE 'UTC', "
    "'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS starts_at, "
    "to_char(ends_at AT TIME ZONE 'UTC', "
    "'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS ends_at, "
    "to_char(created_at AT TIME ZONE 'UTC', "
    "'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS created_at, "
    "to_char(updated_at AT TIME ZONE 'UTC', "
    "'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS updated_at";

/// Builds the JSON object for one maintenance_windows row.
Json::Value window_to_json(const drogon::orm::Row& row) {
  Json::Value obj;
  obj["id"] = row.at("id").as<int64_t>();
  obj["starts_at"] = row.at("starts_at").as<std::string>();
  obj["ends_at"] = row.at("ends_at").as<std::string>();
  obj["created_at"] = row.at("created_at").as<std::string>();
  obj["updated_at"] = row.at("updated_at").as<std::string>();
  return obj;
}

/// Maps a database error to the HTTP response a client can act on.
///
/// A window whose period is inverted violates the check constraint, and a
/// timestamp that is not RFC 3339 is rejected by the cast; both are the
/// caller's mistake, not a server fault, so they answer 400 rather than 500.
void send_window_db_error(const std::function<void(const HttpResponsePtr&)>& cb,
                          const DrogonDbException& e) {
  const std::string what = e.base().what();
  LOG_ERROR << fmt::format("MaintenanceController DB error: {}", what);
  if (what.find("ck_maintenance_windows_period") != std::string::npos) {
    send_error(cb, "ends_at must be after starts_at", k400BadRequest);
    return;
  }
  if (what.find("invalid input syntax for type timestamp") !=
          std::string::npos ||
      what.find("invalid input syntax for type timestamptz") !=
          std::string::npos) {
    send_error(cb, "starts_at and ends_at must be RFC 3339 timestamps",
               k400BadRequest);
    return;
  }
  send_db_internal_server_error(cb, e);
}

/// Identity of the super admin performing the change, as inserted by
/// SuperAdminAuthFilter. Empty when the attribute is missing, which the schema
/// tolerates (created_by is nullable).
std::string admin_user_id(const HttpRequestPtr& req) {
  // get() returns a default-constructed value when the attribute is absent,
  // which the schema tolerates (created_by is nullable).
  return req->getAttributes()->get<std::string>("user_id");
}

}  // namespace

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

void MaintenanceController::get_schedule(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& cb) {
  (void)req;
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  // The window that is running now, or - if none is - the next one. Ordering
  // by starts_at makes the current window win, because it is the earliest one
  // that has not ended yet.
  const std::string sql = fmt::format(
      "SELECT {} FROM maintenance_windows "
      "WHERE cancelled_at IS NULL AND ends_at > NOW() "
      "ORDER BY starts_at LIMIT 1",
      kWindowColumns);

  dbClient->execSqlAsync(
      sql,
      [callbackPtr](const Result& r) {
        try {
          if (r.empty()) {
            // No announcement: a JSON null rather than an empty object, so a
            // client can tell "nothing planned" from a malformed answer.
            (*callbackPtr)(HttpResponse::newHttpJsonResponse(Json::Value()));
            return;
          }
          (*callbackPtr)(
              HttpResponse::newHttpJsonResponse(window_to_json(r[0])));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format(
              "MaintenanceController::get_schedule failed: {}", e.what());
          send_internal_server_error(*callbackPtr, e.what());
        }
      },
      [callbackPtr](const DrogonDbException& e) {
        send_window_db_error(*callbackPtr, e);
      });
}

void MaintenanceController::list_windows(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& cb) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  // Upcoming and current windows by default; ?include_past=true adds the
  // history a super admin needs to see what was announced before.
  const bool include_past = req->getParameter("include_past") == "true";
  const std::string sql = fmt::format(
      "SELECT {} FROM maintenance_windows "
      "WHERE cancelled_at IS NULL {} "
      "ORDER BY starts_at",
      kWindowColumns, include_past ? "" : "AND ends_at > NOW()");

  dbClient->execSqlAsync(
      sql,
      [callbackPtr](const Result& r) {
        try {
          Json::Value arr(Json::arrayValue);
          for (const auto& row : r) {
            arr.append(window_to_json(row));
          }
          (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format(
              "MaintenanceController::list_windows failed: {}", e.what());
          send_internal_server_error(*callbackPtr, e.what());
        }
      },
      [callbackPtr](const DrogonDbException& e) {
        send_window_db_error(*callbackPtr, e);
      });
}

void MaintenanceController::create_window(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& cb) {
  auto json = req->getJsonObject();
  if (!json || !json->isMember("starts_at") || !json->isMember("ends_at") ||
      !(*json)["starts_at"].isString() || !(*json)["ends_at"].isString()) {
    send_error(cb, "starts_at and ends_at are required RFC 3339 strings",
               k400BadRequest);
    return;
  }

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));
  const std::string starts_at = (*json)["starts_at"].asString();
  const std::string ends_at = (*json)["ends_at"].asString();
  const std::string created_by = admin_user_id(req);

  // Announcements must not overlap: two banners for the same period is a
  // configuration mistake, and the window a super admin meant to change is
  // corrected with PATCH instead. The database cannot express this cheaply,
  // so the check is a query inside the same transaction as the insert.
  //
  // The clash test is guarded by the period being well-formed: an inverted
  // period (ends_at <= starts_at) would otherwise "overlap" every window and
  // answer 409, hiding the caller's real mistake. Left out of the clash test,
  // the insert is attempted and rejected by ck_maintenance_windows_period,
  // which send_window_db_error maps to 400.
  const std::string sql = fmt::format(
      "WITH clash AS ("
      "  SELECT 1 FROM maintenance_windows"
      "  WHERE cancelled_at IS NULL"
      "    AND $1::timestamptz < $2::timestamptz"
      "    AND starts_at <= $2::timestamptz AND ends_at >= $1::timestamptz"
      "  LIMIT 1"
      ") "
      "INSERT INTO maintenance_windows (starts_at, ends_at, created_by) "
      "SELECT $1::timestamptz, $2::timestamptz, "
      "       NULLIF($3, '')::uuid "
      "WHERE NOT EXISTS (SELECT 1 FROM clash) "
      "RETURNING {}",
      kWindowColumns);

  dbClient->execSqlAsync(
      sql,
      [callbackPtr](const Result& r) {
        try {
          if (r.empty()) {
            // The clash branch: nothing was inserted.
            send_error(*callbackPtr,
                       "an active maintenance window already covers this "
                       "period",
                       k409Conflict);
            return;
          }
          auto resp = HttpResponse::newHttpJsonResponse(window_to_json(r[0]));
          resp->setStatusCode(k201Created);
          (*callbackPtr)(resp);
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format(
              "MaintenanceController::create_window failed: {}", e.what());
          send_internal_server_error(*callbackPtr, e.what());
        }
      },
      [callbackPtr](const DrogonDbException& e) {
        send_window_db_error(*callbackPtr, e);
      },
      starts_at, ends_at, created_by);
}

void MaintenanceController::update_window(
    const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& cb,
    const std::string& window_id) {
  auto json = req->getJsonObject();
  if (!json || !json->isMember("starts_at") || !json->isMember("ends_at") ||
      !(*json)["starts_at"].isString() || !(*json)["ends_at"].isString()) {
    send_error(cb, "starts_at and ends_at are required RFC 3339 strings",
               k400BadRequest);
    return;
  }

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));
  const std::string starts_at = (*json)["starts_at"].asString();
  const std::string ends_at = (*json)["ends_at"].asString();

  const std::string sql = fmt::format(
      "UPDATE maintenance_windows SET starts_at = $2::timestamptz, "
      "ends_at = $3::timestamptz, updated_at = NOW() "
      "WHERE id = $1::bigint AND cancelled_at IS NULL "
      "RETURNING {}",
      kWindowColumns);

  dbClient->execSqlAsync(
      sql,
      [callbackPtr](const Result& r) {
        try {
          if (r.empty()) {
            send_error(*callbackPtr, "Maintenance window not found",
                       k404NotFound);
            return;
          }
          (*callbackPtr)(
              HttpResponse::newHttpJsonResponse(window_to_json(r[0])));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format(
              "MaintenanceController::update_window failed: {}", e.what());
          send_internal_server_error(*callbackPtr, e.what());
        }
      },
      [callbackPtr](const DrogonDbException& e) {
        send_window_db_error(*callbackPtr, e);
      },
      window_id, starts_at, ends_at);
}

void MaintenanceController::cancel_window(
    const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& cb,
    const std::string& window_id) {
  (void)req;
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  // Soft cancel: the row stays so a super admin can still see what was
  // announced and withdrawn.
  const std::string sql =
      "UPDATE maintenance_windows SET cancelled_at = NOW(), "
      "updated_at = NOW() "
      "WHERE id = $1::bigint AND cancelled_at IS NULL";

  dbClient->execSqlAsync(
      sql,
      [callbackPtr](const Result& r) {
        if (r.affectedRows() == 0) {
          send_error(*callbackPtr, "Maintenance window not found",
                     k404NotFound);
          return;
        }
        auto resp = HttpResponse::newHttpResponse();
        resp->setStatusCode(k204NoContent);
        (*callbackPtr)(resp);
      },
      [callbackPtr](const DrogonDbException& e) {
        send_window_db_error(*callbackPtr, e);
      },
      window_id);
}