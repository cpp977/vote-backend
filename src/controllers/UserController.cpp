/**
 *
 *  UserController.cpp
 *  Implementation of the user management controller.
 *
 *  Super-admin endpoints:
 *    GET  /admin/users          – list users (id, username, role, active state)
 *    GET  /admin/users/{1}      – get a specific user by ID
 *    POST /admin/users/{1}/question-admin – promote to question admin
 *    POST /admin/users/{1}/inactive – set a user inactive
 *    POST /admin/users/{1}/active   – set a user active
 *
 *  User endpoint:
 *    DELETE /users/me/delete    – delete the authenticated user's own account
 *                                 (JwtAuthFilter-protected).
 *
 *  Unrestricted endpoints:
 *    GET /version - version baked into the binary at configure time.
 *    GET /health - liveness/readiness probe, includes a DB round trip.
 */

#include "vote-backend/controllers/UserController.hpp"

#include <drogon/HttpAppFramework.h>
#include <drogon/HttpResponse.h>
#include <drogon/drogon.h>
#include <drogon/orm/DbClient.h>
#include <drogon/orm/Exception.h>
#include <fmt/format.h>
#include <json/json.h>
#include <trantor/utils/Logger.h>

#include <string>
#include <vector>

#include "vote-backend/utils/ErrorResponse.hpp"
#include "vote-backend/utils/UserRole.hpp"

// Provided by CMake (see target_compile_definitions) from
// project(vote-backend VERSION ...), so the reported version always matches the
// binary that is actually running.
#ifndef VOTE_BACKEND_VERSION
#define VOTE_BACKEND_VERSION "unknown"
#endif

using namespace drogon;
using drogon::orm::DrogonDbException;
using drogon::orm::Result;

void UserController::list_users(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& cb) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  const std::string sql =
      "SELECT id, username, role, is_active FROM users ORDER BY username";

  dbClient->execSqlAsync(
      sql,
      [callbackPtr](const Result& r) {
        try {
          Json::Value arr(Json::arrayValue);
          for (const auto& row : r) {
            // Return both ID and username fields
            Json::Value userObj;
            userObj["id"] = row.at("id").as<std::string>();
            userObj["username"] = row.at("username").as<std::string>();
            userObj["role"] = row.at("role").as<std::string>();
            userObj["is_admin"] = vote_backend::utils::has_legacy_admin_flag(
                row.at("role").as<std::string>());
            userObj["is_active"] = row.at("is_active").as<bool>();
            arr.append(userObj);
          }
          (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format("UserController::list_users failed: {}",
                                   e.what());
          send_internal_server_error(*callbackPtr, e.what());
        }
      },
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("UserController::list_users DB error: {}",
                                 e.base().what());
        send_db_internal_server_error(*callbackPtr, e);
      });
}

void UserController::get_user_by_id(
    const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& cb,
    const std::string& user_id) {
  auto dbClient = app().getDbClient();

  // Query to retrieve all user columns except password_hash for the given ID
  const std::string sql =
      "SELECT id, username, email, birth_year, gender, "
      "nationality, region, created_at, updated_at, role, is_active "
      "FROM users WHERE id = $1 ORDER BY username";

  dbClient->execSqlAsync(
      sql,
      [cb](const Result& r) {
        try {
          if (r.size() == 0) {
            send_error(cb, "User not found", k404NotFound);
            return;
          }

          const auto& row = r[0];
          Json::Value userObj;

          // Map all columns except password_hash
          userObj["id"] = row.at("id").as<std::string>();
          userObj["username"] = row.at("username").as<std::string>();
          userObj["email"] = row.at("email").as<std::string>();
          userObj["birth_year"] = row.at("birth_year").as<int>();
          userObj["gender"] = row.at("gender").as<std::string>();
          userObj["nationality"] = row.at("nationality").as<std::string>();
          if (!row.at("region").isNull()) {
            userObj["region"] = row.at("region").as<std::string>();
          }
          userObj["created_at"] = row.at("created_at").as<std::string>();
          userObj["updated_at"] = row.at("updated_at").as<std::string>();
          userObj["role"] = row.at("role").as<std::string>();
          userObj["is_admin"] = vote_backend::utils::has_legacy_admin_flag(
              row.at("role").as<std::string>());
          userObj["is_active"] = row.at("is_active").as<bool>();

          (cb)(HttpResponse::newHttpJsonResponse(userObj));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format("UserController::get_user_by_id failed: {}",
                                   e.what());
          send_internal_server_error(cb, e.what());
        }
      },
      [cb](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("UserController::get_user_by_id DB error: {}",
                                 e.base().what());
        send_db_internal_server_error(cb, e);
      },
      user_id);
}

void UserController::promote_to_question_admin(
    const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& cb,
    const std::string& user_id) {
  auto dbClient = app().getDbClient();

  // This statement can only promote a regular user. In particular, there is
  // no request-controlled role value and a super admin is never demoted.
  const std::string sql =
      "UPDATE users SET "
      "role = CASE role WHEN 'user' THEN 'question_admin'::user_role "
      "ELSE role END, "
      "updated_at = CASE role WHEN 'user' THEN NOW() ELSE updated_at END "
      "WHERE id = $1 RETURNING id, username, role";

  dbClient->execSqlAsync(
      sql,
      [cb](const Result& r) {
        try {
          if (r.size() == 0) {
            send_error(cb, "User not found", k404NotFound);
            return;
          }

          const auto& row = r[0];
          const std::string role = row.at("role").as<std::string>();
          if (role == "super_admin") {
            send_error(cb, "The super admin role cannot be changed here",
                       k409Conflict);
            return;
          }

          Json::Value respObj;
          respObj["id"] = row.at("id").as<std::string>();
          respObj["username"] = row.at("username").as<std::string>();
          respObj["role"] = role;
          respObj["message"] = "User has question admin role";
          cb(HttpResponse::newHttpJsonResponse(respObj));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format(
              "UserController::promote_to_question_admin failed: {}", e.what());
          send_internal_server_error(cb, e.what());
        }
      },
      [cb](const DrogonDbException& e) {
        LOG_ERROR << fmt::format(
            "UserController::promote_to_question_admin DB error: {}",
            e.base().what());
        send_db_internal_server_error(cb, e);
      },
      user_id);
}

void UserController::set_user_inactive(
    const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& cb,
    const std::string& user_id) {
  auto dbClient = app().getDbClient();

  const std::string sql =
      "UPDATE users SET is_active = false, updated_at = NOW() WHERE id = $1 "
      "RETURNING id, is_active";

  dbClient->execSqlAsync(
      sql,
      [cb](const Result& r) {
        try {
          if (r.size() == 0) {
            send_error(cb, "User not found", k404NotFound);
            return;
          }

          const auto& row = r[0];
          Json::Value respObj;
          respObj["id"] = row.at("id").as<std::string>();
          respObj["is_active"] = row.at("is_active").as<bool>();
          respObj["message"] = "User set to inactive";

          (cb)(HttpResponse::newHttpJsonResponse(respObj));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format(
              "UserController::set_user_inactive failed: {}", e.what());
          send_internal_server_error(cb, e.what());
        }
      },
      [cb](const DrogonDbException& e) {
        LOG_ERROR << fmt::format(
            "UserController::set_user_inactive DB error: {}", e.base().what());
        send_db_internal_server_error(cb, e);
      },
      user_id);
}

void UserController::set_user_active(
    const HttpRequestPtr& req, std::function<void(const HttpResponsePtr&)>&& cb,
    const std::string& user_id) {
  auto dbClient = app().getDbClient();

  const std::string sql =
      "UPDATE users SET is_active = true, updated_at = NOW() WHERE id = $1 "
      "RETURNING id, is_active";

  dbClient->execSqlAsync(
      sql,
      [cb](const Result& r) {
        try {
          if (r.size() == 0) {
            send_error(cb, "User not found", k404NotFound);
            return;
          }

          const auto& row = r[0];
          Json::Value respObj;
          respObj["id"] = row.at("id").as<std::string>();
          respObj["is_active"] = row.at("is_active").as<bool>();
          respObj["message"] = "User set to active";

          (cb)(HttpResponse::newHttpJsonResponse(respObj));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format("UserController::set_user_active failed: {}",
                                   e.what());
          send_internal_server_error(cb, e.what());
        }
      },
      [cb](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("UserController::set_user_active DB error: {}",
                                 e.base().what());
        send_db_internal_server_error(cb, e);
      },
      user_id);
}

// ---------------------------------------------------------------------------
// DELETE /users/me/delete
//
// Deletes the authenticated user's own account. The JwtAuthFilter stores the
// caller's user_id in the request attributes.
//
// The endpoint path (/users/me/delete) ensures the user can only delete their
// own account—the user ID comes from the JWT token, not the request path.
//
// The database cascade rules handle the dependent rows automatically:
//   - refresh_tokens  ON DELETE CASCADE  → all tokens are removed
//   - questions       ON DELETE SET NULL → submitted_by/reviewed_by become NULL
//   - question_user   has no FK to users → rows are kept (hash is opaque)
// ---------------------------------------------------------------------------
void UserController::delete_user(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& cb) {
  // Retrieve the caller's identity from the JWT (set by JwtAuthFilter).
  auto user_id = req->attributes()->get<std::string>("user_id");
  LOG_DEBUG << fmt::format("Deleting user with id={}", user_id);
  if (user_id.empty()) {
    send_error(cb, "Unauthorized", k401Unauthorized);
    return;
  }

  auto dbClient = app().getDbClient();

  const std::string sql = "DELETE FROM users WHERE id = $1 RETURNING id";

  dbClient->execSqlAsync(
      sql,
      [cb](const Result& r) {
        try {
          if (r.size() == 0) {
            send_error(cb, "User not found", k404NotFound);
            return;
          }

          auto resp = HttpResponse::newHttpResponse();
          resp->setStatusCode(k204NoContent);
          cb(resp);
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format("UserController::delete_user failed: {}",
                                   e.what());
          send_internal_server_error(cb, e.what());
        }
      },
      [cb](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("UserController::delete_user DB error: {}",
                                 e.base().what());
        send_db_internal_server_error(cb, e);
      },
      user_id);
}

void UserController::list_countries(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& cb) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  // Query to retrieve all countries
  const std::string sql = "SELECT code, name FROM countries ORDER BY name";

  dbClient->execSqlAsync(
      sql,
      [callbackPtr](const Result& r) {
        try {
          Json::Value arr(Json::arrayValue);
          for (const auto& row : r) {
            // Return both code and name fields
            Json::Value countryObj;
            countryObj["code"] = row.at("code").as<std::string>();
            countryObj["name"] = row.at("name").as<std::string>();
            arr.append(countryObj);
          }
          (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format("UserController::list_countries failed: {}",
                                   e.what());
          send_internal_server_error(*callbackPtr, e.what());
        }
      },
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("UserController::list_countries DB error: {}",
                                 e.base().what());
        send_db_internal_server_error(*callbackPtr, e);
      });
}

void UserController::list_regions(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& cb) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  // Query to retrieve all regions
  const std::string sql =
      "SELECT code, name, country_code FROM regions ORDER BY country_code, "
      "code";

  dbClient->execSqlAsync(
      sql,
      [callbackPtr](const Result& r) {
        try {
          Json::Value arr(Json::arrayValue);
          for (const auto& row : r) {
            // Return code, name, and country_code fields
            Json::Value regionObj;
            regionObj["code"] = row.at("code").as<std::string>();
            regionObj["name"] = row.at("name").as<std::string>();
            regionObj["country_code"] =
                row.at("country_code").as<std::string>();
            arr.append(regionObj);
          }
          (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format("UserController::list_regions failed: {}",
                                   e.what());
          send_internal_server_error(*callbackPtr, e.what());
        }
      },
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("UserController::list_regions DB error: {}",
                                 e.base().what());
        send_db_internal_server_error(*callbackPtr, e);
      });
}

void UserController::get_version(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& cb) {
  (void)req;  // unused

  Json::Value ret;
  ret["version"] = VOTE_BACKEND_VERSION;
  cb(HttpResponse::newHttpJsonResponse(ret));
}

void UserController::get_health(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& cb) {
  (void)req;  // unused

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  // A trivial round trip, not a bare 200: the process answering while the
  // database is gone is exactly the state a monitor has to see. The probe is
  // expected to run every 30s or so, so the query must stay this cheap.
  dbClient->execSqlAsync(
      "SELECT 1",
      [callbackPtr](const Result& r) {
        (void)r;
        Json::Value ret;
        ret["status"] = "ok";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        // A probe result must never be served from a cache.
        resp->addHeader("Cache-Control", "no-store");
        (*callbackPtr)(resp);
      },
      [callbackPtr](const DrogonDbException& e) {
        // Details go to the log only; the probe just needs the status code.
        LOG_ERROR << fmt::format("UserController::get_health DB error: {}",
                                 e.base().what());
        Json::Value ret;
        ret["status"] = "error";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k503ServiceUnavailable);
        resp->addHeader("Cache-Control", "no-store");
        (*callbackPtr)(resp);
      });
}
