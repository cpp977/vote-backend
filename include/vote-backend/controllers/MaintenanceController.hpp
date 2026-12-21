/**
 *
 *  MaintenanceController.h
 *  Controller for maintenance endpoints.
 *
 *  Public:
 *    GET /maintenance/status   – whether a maintenance window is active. The
 *                                reverse proxy exempts this path from its 503.
 *    GET /maintenance/schedule – the current or next *announced* window, or
 *                                null. Also exempt from the 503, so the
 *                                announcement stays readable while the
 *                                deployment is gated.
 *
 *  Super admin (SuperAdminAuthFilter):
 *    GET    /admin/maintenance        – upcoming and current windows
 *    POST   /admin/maintenance        – announce a window
 *    PATCH  /admin/maintenance/{1}    – correct a window
 *    DELETE /admin/maintenance/{1}    – cancel a window (soft)
 *
 *  The schedule is only an announcement: what actually answers 503 is the
 *  maintenance flag file (see MaintenanceController::is_active).
 */

#pragma once

#include <drogon/HttpController.h>
#include <drogon/HttpRequest.h>
#include <drogon/HttpTypes.h>

using namespace drogon;

class MaintenanceController
    : public drogon::HttpController<MaintenanceController> {
 public:
  METHOD_LIST_BEGIN
  // Unrestricted endpoint reporting the maintenance state as a bare JSON
  // boolean (true while a maintenance window is active).
  ADD_METHOD_TO(MaintenanceController::get_status, "/maintenance/status",
                drogon::Get, drogon::Options);
  // Unrestricted endpoint reporting the announced window, if any.
  ADD_METHOD_TO(MaintenanceController::get_schedule, "/maintenance/schedule",
                drogon::Get, drogon::Options);
  // Super-admin-only maintenance window management.
  ADD_METHOD_TO(MaintenanceController::list_windows, "/admin/maintenance",
                drogon::Get, drogon::Options, "SuperAdminAuthFilter");
  ADD_METHOD_TO(MaintenanceController::create_window, "/admin/maintenance",
                drogon::Post, drogon::Options, "SuperAdminAuthFilter");
  ADD_METHOD_TO(MaintenanceController::update_window, "/admin/maintenance/{1}",
                drogon::Patch, drogon::Options, "SuperAdminAuthFilter");
  ADD_METHOD_TO(MaintenanceController::cancel_window, "/admin/maintenance/{1}",
                drogon::Delete, drogon::Options, "SuperAdminAuthFilter");
  METHOD_LIST_END

  void get_status(const HttpRequestPtr& req,
                  std::function<void(const HttpResponsePtr&)>&& cb);

  void get_schedule(const HttpRequestPtr& req,
                    std::function<void(const HttpResponsePtr&)>&& cb);

  void list_windows(const HttpRequestPtr& req,
                    std::function<void(const HttpResponsePtr&)>&& cb);

  void create_window(const HttpRequestPtr& req,
                     std::function<void(const HttpResponsePtr&)>&& cb);

  void update_window(const HttpRequestPtr& req,
                     std::function<void(const HttpResponsePtr&)>&& cb,
                     const std::string& window_id);

  void cancel_window(const HttpRequestPtr& req,
                     std::function<void(const HttpResponsePtr&)>&& cb,
                     const std::string& window_id);

  /// Path of the flag file the in-process gate tests, empty when the gate is
  /// disabled. Read once and cached: the path cannot change at runtime, while
  /// is_active() is consulted per request.
  static const std::string& flag_file();

  /// Whether a maintenance window is currently active, i.e. whether the
  /// configured flag file exists. This is the single answer both the gate in
  /// main.cpp and the status endpoint use, so they cannot disagree.
  static bool is_active();
};