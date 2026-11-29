/**
 *
 *  MaintenanceController.h
 *  Controller for the maintenance status endpoint.
 *
 *  Provides the unrestricted GET /maintenance/status endpoint, which reports
 *  whether the deployment is currently in a maintenance window. The reverse
 *  proxy exempts this path from the maintenance gate so a client can always
 *  discover the state.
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
  METHOD_LIST_END

  void get_status(const HttpRequestPtr& req,
                  std::function<void(const HttpResponsePtr&)>&& cb);

  /// Path of the flag file the in-process gate tests, empty when the gate is
  /// disabled. Read once and cached: the path cannot change at runtime, while
  /// [is_active] is consulted per request.
  static const std::string& flag_file();

  /// Whether a maintenance window is currently active, i.e. whether the
  /// configured flag file exists. This is the single answer both the gate in
  /// `main.cpp` and the status endpoint use, so they cannot disagree.
  static bool is_active();
};