#include "vote-backend/filters/RoleAuthFilter.hpp"

#include <drogon/HttpAppFramework.h>
#include <drogon/HttpResponse.h>
#include <json/json.h>

#include <string>
#include <utility>

#include "vote-backend/utils/JwtService.hpp"
#include "vote-backend/utils/UserRole.hpp"

using namespace drogon;
using namespace vote_backend::utils;

namespace {

enum class RequiredPrivilege { question_admin, super_admin };

void authorize(const HttpRequestPtr& req, FilterCallback&& filterCb,
               FilterChainCallback&& nextCb,
               RequiredPrivilege required_privilege) {
  const auto auth_header = req->getHeader("Authorization");
  if (auth_header.empty() || !auth_header.starts_with("Bearer ")) {
    Json::Value err;
    err["error"] = "Missing or malformed Authorization header";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k401Unauthorized);
    filterCb(resp);
    return;
  }

  const std::string token = auth_header.substr(7);
  const Json::Value claims = make_jwt_service().verify_token(token);
  if (claims.isNull() || claims.empty()) {
    Json::Value err;
    err["error"] = "Invalid or expired token";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k401Unauthorized);
    filterCb(resp);
    return;
  }

  if (!claims.isMember("is_active") || !claims["is_active"].isBool() ||
      !claims["is_active"].asBool()) {
    Json::Value err;
    err["error"] = "User account is not active";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k423Locked);
    filterCb(resp);
    return;
  }

  // Deployed Android clients may present a legacy token with only is_admin.
  // That snapshot represented full admin access, so map it to super_admin.
  // A present role always wins; a conflicting legacy flag must not escalate it.
  std::string role;
  if (claims.isMember("role")) {
    if (claims["role"].isString()) {
      role = claims["role"].asString();
    }
  } else if (claims.isMember("is_admin") && claims["is_admin"].isBool() &&
             claims["is_admin"].asBool()) {
    role = SUPER_ADMIN_ROLE;
  }

  const bool allowed = required_privilege == RequiredPrivilege::super_admin
                           ? is_super_admin(role)
                           : can_administer_questions(role);
  if (!allowed) {
    Json::Value err;
    err["error"] = required_privilege == RequiredPrivilege::super_admin
                       ? "Super admin privileges required"
                       : "Question admin privileges required";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k403Forbidden);
    filterCb(resp);
    return;
  }

  if (claims.isMember("sub") && claims["sub"].isString()) {
    req->attributes()->insert("user_id", claims["sub"].asString());
  }
  req->attributes()->insert("role", role);
  nextCb();
}

}  // namespace

void QuestionAdminAuthFilter::doFilter(const HttpRequestPtr& req,
                                       FilterCallback&& filterCb,
                                       FilterChainCallback&& nextCb) {
  authorize(req, std::move(filterCb), std::move(nextCb),
            RequiredPrivilege::question_admin);
}

void SuperAdminAuthFilter::doFilter(const HttpRequestPtr& req,
                                    FilterCallback&& filterCb,
                                    FilterChainCallback&& nextCb) {
  authorize(req, std::move(filterCb), std::move(nextCb),
            RequiredPrivilege::super_admin);
}
