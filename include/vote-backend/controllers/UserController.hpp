/**
 *
 *  UserController.h
 *  Controller for user management endpoints.
 *
 * Provides super-admin endpoints to list/view users, activate/deactivate
 * users, and promote regular users to question admin. Regular users can delete
 * their own account through the JwtAuthFilter-protected endpoint.
 */

#pragma once

#include <drogon/HttpController.h>
#include <drogon/HttpRequest.h>
#include <drogon/HttpTypes.h>

using namespace drogon;

class UserController : public drogon::HttpController<UserController> {
 public:
  METHOD_LIST_BEGIN
  // Super-admin-only endpoint to list users with role and active state
  ADD_METHOD_TO(UserController::list_users, "/admin/users", drogon::Get,
                drogon::Options, "SuperAdminAuthFilter");
  // Super-admin-only endpoint to get a specific user by ID (all fields except
  // password_hash)
  ADD_METHOD_TO(UserController::get_user_by_id, "/admin/users/{1}", drogon::Get,
                drogon::Options, "SuperAdminAuthFilter");
  // Super-admin-only endpoint to grant the question-admin role. This route
  // deliberately has no way to grant or change the super-admin role.
  ADD_METHOD_TO(UserController::promote_to_question_admin,
                "/admin/users/{1}/question-admin", drogon::Post,
                drogon::Options, "SuperAdminAuthFilter");
  // Super-admin-only endpoint to set a user with a given id inactive
  ADD_METHOD_TO(UserController::set_user_inactive, "/admin/users/{1}/inactive",
                drogon::Post, drogon::Options, "SuperAdminAuthFilter");
  // Super-admin-only endpoint to set a given user active
  ADD_METHOD_TO(UserController::set_user_active, "/admin/users/{1}/active",
                drogon::Post, drogon::Options, "SuperAdminAuthFilter");
  // User endpoint to delete the authenticated user's own account.
  // Protected by JwtAuthFilter; only the calling user can delete themselves.
  ADD_METHOD_TO(UserController::delete_user, "/users/me/delete", drogon::Delete,
                drogon::Options, "JwtAuthFilter");
  // Unrestricted endpoint to list all countries
  ADD_METHOD_TO(UserController::list_countries, "/countries", drogon::Get,
                drogon::Options);
  // Unrestricted endpoint to list all regions
  ADD_METHOD_TO(UserController::list_regions, "/regions", drogon::Get,
                drogon::Options);
  // Unrestricted endpoint to get the backend version
  ADD_METHOD_TO(UserController::get_version, "/version", drogon::Get,
                drogon::Options);
  // Unrestricted endpoint monitoring probes: reports 200 only while the
  // database answers, 503 otherwise.
  ADD_METHOD_TO(UserController::get_health, "/health", drogon::Get,
                drogon::Options);
  METHOD_LIST_END

  void list_users(const HttpRequestPtr& req,
                  std::function<void(const HttpResponsePtr&)>&& cb);

  void get_user_by_id(const HttpRequestPtr& req,
                      std::function<void(const HttpResponsePtr&)>&& cb,
                      const std::string& user_id);

  void promote_to_question_admin(
      const HttpRequestPtr& req,
      std::function<void(const HttpResponsePtr&)>&& cb,
      const std::string& user_id);

  void set_user_inactive(const HttpRequestPtr& req,
                         std::function<void(const HttpResponsePtr&)>&& cb,
                         const std::string& user_id);

  void set_user_active(const HttpRequestPtr& req,
                       std::function<void(const HttpResponsePtr&)>&& cb,
                       const std::string& user_id);

  void delete_user(const HttpRequestPtr& req,
                   std::function<void(const HttpResponsePtr&)>&& cb);

  void list_countries(const HttpRequestPtr& req,
                      std::function<void(const HttpResponsePtr&)>&& cb);

  void list_regions(const HttpRequestPtr& req,
                    std::function<void(const HttpResponsePtr&)>&& cb);

  void get_version(const HttpRequestPtr& req,
                   std::function<void(const HttpResponsePtr&)>&& cb);

  void get_health(const HttpRequestPtr& req,
                  std::function<void(const HttpResponsePtr&)>&& cb);
};
