#include <doctest/doctest.h>
#include <drogon/HttpRequest.h>
#include <drogon/HttpResponse.h>
#include <json/json.h>
#include <jwt-cpp/traits/open-source-parsers-jsoncpp/defaults.h>

#include <chrono>
#include <optional>
#include <string>

#include "vote-backend/filters/RoleAuthFilter.hpp"
#include "vote-backend/utils/JwtService.hpp"

using namespace drogon;
using namespace vote_backend::utils;

namespace {

const std::string kTestUserId = "550e8400-e29b-41d4-a716-446655440000";
const std::string kTestSecret = "test-secret-key-for-unit-tests-only-32chars";

struct FilterResult {
  int status{0};
  bool next_called{false};
  bool filter_called{false};
  HttpResponsePtr response;
};

template <typename Filter>
FilterResult run_filter(Filter& filter, const HttpRequestPtr& req) {
  FilterResult result;
  filter.doFilter(
      req,
      [&](const HttpResponsePtr& response) {
        result.filter_called = true;
        result.response = response;
        result.status = static_cast<int>(response->statusCode());
      },
      [&]() { result.next_called = true; });
  return result;
}

HttpRequestPtr request_with_token(const std::string& token) {
  auto req = HttpRequest::newHttpRequest();
  req->setPath("/admin/things");
  req->addHeader("Authorization", "Bearer " + token);
  return req;
}

std::string signed_token(const std::string& issuer, const std::string& secret,
                         std::chrono::system_clock::time_point issued_at,
                         std::chrono::system_clock::time_point expires_at,
                         std::optional<std::string> role = std::nullopt,
                         bool is_active = true,
                         std::optional<bool> legacy_admin = std::nullopt) {
  auto builder = jwt::create();
  builder.set_issuer(issuer)
      .set_type("JWT")
      .set_subject(kTestUserId)
      .set_issued_at(issued_at)
      .set_expires_at(expires_at)
      .set_payload_claim("username", jwt::claim(std::string("testuser")))
      .set_payload_claim("type", jwt::claim(std::string("access")))
      .set_payload_claim("is_active", jwt::claim(is_active))
      .set_id("role-filter-test-jti");
  if (role) {
    builder.set_payload_claim("role", jwt::claim(*role));
  }
  if (legacy_admin) {
    builder.set_payload_claim("is_admin", jwt::claim(*legacy_admin));
  }
  return builder.sign(jwt::algorithm::hs256{secret});
}

class RoleAuthFilterFixture {
 public:
  RoleAuthFilterFixture() : service(kTestSecret, 15, 7) {}

  JwtService service;
};

}  // namespace

TEST_SUITE("RoleAuthFilter Tests") {
  TEST_CASE_FIXTURE(
      RoleAuthFilterFixture,
      "Question admin filter rejects missing and invalid tokens") {
    QuestionAdminAuthFilter filter;

    auto missing = HttpRequest::newHttpRequest();
    auto missing_result = run_filter(filter, missing);
    CHECK(missing_result.status == k401Unauthorized);
    CHECK_FALSE(missing_result.next_called);

    auto invalid_result =
        run_filter(filter, request_with_token("invalid.token.here"));
    CHECK(invalid_result.status == k401Unauthorized);
    CHECK_FALSE(invalid_result.next_called);
  }

  TEST_CASE_FIXTURE(
      RoleAuthFilterFixture,
      "Question admin filter rejects regular users and bad roles") {
    QuestionAdminAuthFilter filter;
    auto user_token =
        service.generate_access_token(kTestUserId, "user", "user");
    auto user_result = run_filter(filter, request_with_token(user_token));
    CHECK(user_result.status == k403Forbidden);
    CHECK_FALSE(user_result.next_called);

    const auto now = std::chrono::system_clock::now();
    auto missing_role = signed_token("vote-backend", kTestSecret, now,
                                     now + std::chrono::minutes(15));
    auto missing_result = run_filter(filter, request_with_token(missing_role));
    CHECK(missing_result.status == k403Forbidden);

    auto unknown_role = signed_token("vote-backend", kTestSecret, now,
                                     now + std::chrono::minutes(15), "root");
    auto unknown_result = run_filter(filter, request_with_token(unknown_role));
    CHECK(unknown_result.status == k403Forbidden);
  }

  TEST_CASE_FIXTURE(RoleAuthFilterFixture,
                    "Question admin filter allows both administrative roles") {
    QuestionAdminAuthFilter filter;
    for (const std::string role :
         {std::string("question_admin"), std::string("super_admin")}) {
      auto token = service.generate_access_token(kTestUserId, "admin", role);
      auto req = request_with_token(token);
      auto result = run_filter(filter, req);

      CHECK(result.next_called);
      CHECK_FALSE(result.filter_called);
      CHECK(req->attributes()->get<std::string>("user_id") == kTestUserId);
      CHECK(req->attributes()->get<std::string>("role") == role);
    }
  }

  TEST_CASE_FIXTURE(RoleAuthFilterFixture,
                    "Legacy Android admin tokens remain accepted") {
    const auto now = std::chrono::system_clock::now();
    auto legacy_admin =
        signed_token("vote-backend", kTestSecret, now,
                     now + std::chrono::minutes(15), std::nullopt, true, true);

    QuestionAdminAuthFilter question_filter;
    auto question_req = request_with_token(legacy_admin);
    auto question_result = run_filter(question_filter, question_req);
    CHECK(question_result.next_called);
    CHECK(question_req->attributes()->get<std::string>("role") ==
          "super_admin");

    SuperAdminAuthFilter super_filter;
    auto super_req = request_with_token(legacy_admin);
    CHECK(run_filter(super_filter, super_req).next_called);
    CHECK(super_req->attributes()->get<std::string>("role") == "super_admin");

    auto legacy_user =
        signed_token("vote-backend", kTestSecret, now,
                     now + std::chrono::minutes(15), std::nullopt, true, false);
    CHECK(run_filter(question_filter, request_with_token(legacy_user)).status ==
          k403Forbidden);
    CHECK(run_filter(super_filter, request_with_token(legacy_user)).status ==
          k403Forbidden);
  }

  TEST_CASE_FIXTURE(RoleAuthFilterFixture,
                    "An explicit role takes precedence over the legacy flag") {
    const auto now = std::chrono::system_clock::now();
    auto question_token = signed_token("vote-backend", kTestSecret, now,
                                       now + std::chrono::minutes(15),
                                       "question_admin", true, true);

    SuperAdminAuthFilter super_filter;
    CHECK(run_filter(super_filter, request_with_token(question_token)).status ==
          k403Forbidden);
    QuestionAdminAuthFilter question_filter;
    CHECK(run_filter(question_filter, request_with_token(question_token))
              .next_called);

    auto user_token =
        signed_token("vote-backend", kTestSecret, now,
                     now + std::chrono::minutes(15), "user", true, true);
    CHECK(run_filter(question_filter, request_with_token(user_token)).status ==
          k403Forbidden);
    CHECK(run_filter(super_filter, request_with_token(user_token)).status ==
          k403Forbidden);
  }

  TEST_CASE_FIXTURE(RoleAuthFilterFixture,
                    "Super admin filter allows only super admins") {
    SuperAdminAuthFilter filter;
    for (const std::string role :
         {std::string("user"), std::string("question_admin")}) {
      auto token = service.generate_access_token(kTestUserId, "user", role);
      auto result = run_filter(filter, request_with_token(token));
      CHECK(result.status == k403Forbidden);
      CHECK_FALSE(result.next_called);
    }

    auto token =
        service.generate_access_token(kTestUserId, "root", "super_admin");
    auto req = request_with_token(token);
    auto result = run_filter(filter, req);
    CHECK(result.next_called);
    CHECK_FALSE(result.filter_called);
    CHECK(req->attributes()->get<std::string>("user_id") == kTestUserId);
    CHECK(req->attributes()->get<std::string>("role") == "super_admin");
  }

  TEST_CASE_FIXTURE(RoleAuthFilterFixture,
                    "Role filters preserve inactive-account behavior") {
    const auto now = std::chrono::system_clock::now();
    auto question_token =
        signed_token("vote-backend", kTestSecret, now,
                     now + std::chrono::minutes(15), "question_admin", false);
    QuestionAdminAuthFilter question_filter;
    auto question_result =
        run_filter(question_filter, request_with_token(question_token));
    CHECK(question_result.status == k423Locked);
    CHECK(question_result.response->getJsonObject()
              ->get("error", "")
              .asString() == "User account is not active");

    auto super_token =
        signed_token("vote-backend", kTestSecret, now,
                     now + std::chrono::minutes(15), "super_admin", false);
    SuperAdminAuthFilter super_filter;
    auto super_result =
        run_filter(super_filter, request_with_token(super_token));
    CHECK(super_result.status == k423Locked);
    CHECK_FALSE(super_result.next_called);
  }

  TEST_CASE_FIXTURE(RoleAuthFilterFixture,
                    "Role filters reject expired tokens and wrong issuers") {
    const auto now = std::chrono::system_clock::now();
    QuestionAdminAuthFilter filter;

    auto expired = signed_token(
        "vote-backend", kTestSecret, now - std::chrono::minutes(30),
        now - std::chrono::minutes(15), "question_admin");
    CHECK(run_filter(filter, request_with_token(expired)).status ==
          k401Unauthorized);

    auto wrong_issuer =
        signed_token("wrong-issuer", kTestSecret, now,
                     now + std::chrono::minutes(15), "question_admin");
    CHECK(run_filter(filter, request_with_token(wrong_issuer)).status ==
          k401Unauthorized);

    auto wrong_signature =
        signed_token("vote-backend", "wrong-secret", now,
                     now + std::chrono::minutes(15), "question_admin");
    CHECK(run_filter(filter, request_with_token(wrong_signature)).status ==
          k401Unauthorized);
  }
}  // TEST_SUITE
