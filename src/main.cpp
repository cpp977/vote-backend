#include <fmt/core.h>
#include <spdlog/logger.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <cstdlib>
#include <string>

#include "drogon/HttpAppFramework.h"
#include "vote-backend/controllers/MaintenanceController.hpp"
#include "vote-backend/utils/Config.hpp"

int main() {
  char* conf_path_c = nullptr;
  conf_path_c = std::getenv("VOTE_BACKEND_CONFPATH");
  std::string conf_path = "/etc/vote";
  if (conf_path_c != nullptr) {
    conf_path = conf_path_c;
  }
  if (!trantor::Logger::getSpdLogger()) {
    trantor::Logger::enableSpdLog();
    auto logger = trantor::Logger::getSpdLogger();
    std::vector<spdlog::sink_ptr> sinks;
    sinks.push_back(std::make_shared<spdlog::sinks::stderr_color_sink_mt>());
    for (auto& sink : sinks)
      sink->set_pattern("%Y%m%d %T.%f %6t %^%=8l%$ [%!] %v - %s:%#");
    logger->sinks() = sinks;
  }
  spdlog::flush_every(std::chrono::seconds(1));

  drogon::app().loadConfigFile(fmt::format("{}/config.json", conf_path));

  auto cfg = load_cors_config();

  drogon::app().registerPreRoutingAdvice(
      [cfg](const drogon::HttpRequestPtr& req, drogon::AdviceCallback&& acb,
            drogon::AdviceChainCallback&& accb) {
        if (req->method() == drogon::Options) {
          auto resp = drogon::HttpResponse::newHttpResponse();
          resp->addHeader("Access-Control-Allow-Origin", cfg.allowed_origin);
          resp->addHeader("Access-Control-Allow-Methods", "POST, OPTIONS");
          resp->addHeader("Access-Control-Allow-Headers", "Content-Type");
          resp->setStatusCode(drogon::k204NoContent);
          acb(resp);
          return;
        }
        accb();
      });

  // Maintenance gate. While the configured flag file exists every request is
  // answered with 503, except the two maintenance endpoints clients poll to
  // discover the state and the announced window, and the health endpoint: a
  // probe that failed for the duration of an announced window would report an
  // outage for a deployment that is behaving exactly as intended. The path is
  // read once (MaintenanceController::flag_file caches it), only the existence
  // check runs per request. Deployments behind the nginx reverse proxy leave
  // maintenance_flag_file unset, so this stays off there and nginx alone
  // answers 503.
  drogon::app().registerPreRoutingAdvice(
      [](const drogon::HttpRequestPtr& req, drogon::AdviceCallback&& acb,
         drogon::AdviceChainCallback&& accb) {
        if (req->path() == "/health" || req->path() == "/maintenance/status" ||
            req->path() == "/maintenance/schedule" ||
            !MaintenanceController::is_active()) {
          accb();
          return;
        }
        auto resp = drogon::HttpResponse::newHttpResponse();
        resp->setStatusCode(drogon::k503ServiceUnavailable);
        resp->setContentTypeCode(drogon::CT_APPLICATION_JSON);
        resp->setBody("{\"error\":\"maintenance\"}");
        acb(resp);
      });

  drogon::app().registerPostHandlingAdvice(
      [cfg](const drogon::HttpRequestPtr& req,
            const drogon::HttpResponsePtr& resp) {
        resp->addHeader("Access-Control-Allow-Origin", cfg.allowed_origin);
      });
  drogon::app().run();
  return 0;
}
