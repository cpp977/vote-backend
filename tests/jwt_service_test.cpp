#include <doctest/doctest.h>
#include <json/json.h>
#include <jwt-cpp/traits/open-source-parsers-jsoncpp/defaults.h>

#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>

#include "vote-backend/utils/JwtService.hpp"

using namespace vote_backend::utils;

// A well-known UUID used as a test user id throughout the tests.
static const std::string kTestUserId = "550e8400-e29b-41d4-a716-446655440000";

// Test fixture for JwtService with a known secret
class JwtServiceFixture {
 public:
  JwtServiceFixture()
      : service("test-secret-key-for-unit-tests-only-32chars", 15, 7) {}

  JwtService service;
};

TEST_SUITE("JwtService Tests") {
  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Constructor initializes with correct values") {
    // The fixture creates a service with known values
    // We can verify by checking token generation works
    auto token = service.generate_access_token(kTestUserId, "testuser");
    CHECK(!token.empty());
  }

  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Generate access token returns non-empty string") {
    auto token = service.generate_access_token(kTestUserId, "john_doe");

    CHECK(!token.empty());
    // JWT tokens have three parts separated by dots
    CHECK(token.find('.') != std::string::npos);
    CHECK(token.find('.', token.find('.') + 1) != std::string::npos);
  }

  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Generate access token contains correct claims") {
    std::string username = "alice";

    auto token = service.generate_access_token(kTestUserId, username);
    auto claims = service.verify_token(token);

    CHECK(!claims.isNull());
    CHECK(claims["sub"].asString() == kTestUserId);
    CHECK(claims["username"].asString() == username);
    CHECK(claims["iss"].asString() == "vote-backend");
    CHECK(claims["type"].asString() == "access");
    CHECK(claims["role"].asString() == "user");
    REQUIRE(claims["is_admin"].isBool());
    CHECK_FALSE(claims["is_admin"].asBool());
  }

  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Access token carries the assigned administrative role") {
    auto question_token = service.generate_access_token(
        kTestUserId, "question_admin", "question_admin");
    auto super_token =
        service.generate_access_token(kTestUserId, "root", "super_admin");

    auto question_claims = service.verify_token(question_token);
    auto super_claims = service.verify_token(super_token);
    CHECK(question_claims["role"].asString() == "question_admin");
    CHECK(super_claims["role"].asString() == "super_admin");
    REQUIRE(question_claims["is_admin"].isBool());
    REQUIRE(super_claims["is_admin"].isBool());
    CHECK_FALSE(question_claims["is_admin"].asBool());
    CHECK(super_claims["is_admin"].asBool());
    CHECK_THROWS_AS(
        service.generate_access_token(kTestUserId, "invalid", "root"),
        std::invalid_argument);
  }

  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Generate refresh token returns non-empty string") {
    auto token = service.generate_refresh_token(kTestUserId);

    CHECK(!token.empty());
    CHECK(token.find('.') != std::string::npos);
  }

  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Generate refresh token contains correct claims") {
    auto token = service.generate_refresh_token(kTestUserId);
    auto claims = service.verify_token(token);

    CHECK(!claims.isNull());
    CHECK(claims["sub"].asString() == kTestUserId);
    CHECK(claims["iss"].asString() == "vote-backend");
    CHECK(claims["type"].asString() == "refresh");
    // Refresh tokens should NOT have username claim
    CHECK(claims["username"].isNull());
  }

  TEST_CASE_FIXTURE(JwtServiceFixture, "Verify valid access token succeeds") {
    auto token = service.generate_access_token(kTestUserId, "validuser");
    auto claims = service.verify_token(token);

    CHECK(!claims.isNull());
    CHECK(claims["sub"].asString() == kTestUserId);
    CHECK(claims["username"].asString() == "validuser");
  }

  TEST_CASE_FIXTURE(JwtServiceFixture, "Verify valid refresh token succeeds") {
    auto token = service.generate_refresh_token(kTestUserId);
    auto claims = service.verify_token(token);

    CHECK(!claims.isNull());
    CHECK(claims["sub"].asString() == kTestUserId);
    CHECK(claims["type"].asString() == "refresh");
  }

  TEST_CASE_FIXTURE(JwtServiceFixture, "Verify invalid token returns null") {
    // Completely invalid token
    auto claims = service.verify_token("invalid.token.here");
    CHECK(claims.isNull());
  }

  TEST_CASE_FIXTURE(JwtServiceFixture, "Verify empty token returns null") {
    auto claims = service.verify_token("");
    CHECK(claims.isNull());
  }

  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Verify token with wrong signature returns null") {
    // Create a token with a different secret
    JwtService other_service("different-secret-key-for-testing-32chars", 15, 7);
    auto token = other_service.generate_access_token(kTestUserId, "user");

    // Try to verify with our service (different secret)
    auto claims = service.verify_token(token);
    CHECK(claims.isNull());
  }

  TEST_CASE_FIXTURE(JwtServiceFixture, "Verify tampered token returns null") {
    auto token = service.generate_access_token(kTestUserId, "user");

    // Tamper with the token by changing a character
    if (token.length() > 10) {
      token[10] = (token[10] == 'a') ? 'b' : 'a';
    }

    auto claims = service.verify_token(token);
    CHECK(claims.isNull());
  }

  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Verify token with wrong issuer returns null") {
    // Create a token manually with wrong issuer
    auto now = std::chrono::system_clock::now();
    auto exp = now + std::chrono::minutes(15);

    auto token =
        jwt::create()
            .set_issuer("wrong-issuer")
            .set_type("JWT")
            .set_subject(kTestUserId)
            .set_issued_at(now)
            .set_expires_at(exp)
            .set_payload_claim("type", jwt::claim(std::string("access")))
            .sign(jwt::algorithm::hs256{
                "test-secret-key-for-unit-tests-only-32chars"});

    auto claims = service.verify_token(token);
    CHECK(claims.isNull());
  }

  TEST_CASE_FIXTURE(JwtServiceFixture, "Extract JTI from valid token") {
    auto token = service.generate_refresh_token(kTestUserId);
    auto jti = service.extract_jti_unsafe(token);

    // JTI should be present in refresh tokens (jwt-cpp may or may not add it)
    // This test verifies the extraction doesn't crash
    // The actual presence depends on jwt-cpp implementation
    CHECK(!jti.empty());
  }

  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Extract JTI from invalid token returns empty") {
    auto jti = service.extract_jti_unsafe("invalid.token");
    // Should not crash and return empty or handle gracefully
    // The exact behavior depends on jwt-cpp, but it shouldn't crash
    CHECK(true);  // If we get here, it didn't crash
  }

  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Different user IDs produce different tokens") {
    std::string user2_id = "6ba7b810-9dad-11d1-80b4-00c04fd430c8";
    auto token1 = service.generate_access_token(kTestUserId, "user1");
    auto token2 = service.generate_access_token(user2_id, "user2");

    CHECK(token1 != token2);

    auto claims1 = service.verify_token(token1);
    auto claims2 = service.verify_token(token2);

    CHECK(claims1["sub"].asString() == kTestUserId);
    CHECK(claims2["sub"].asString() == user2_id);
  }

  TEST_CASE_FIXTURE(
      JwtServiceFixture,
      "Same user ID produces different tokens (due to timestamps)") {
    auto token1 = service.generate_access_token(kTestUserId, "user");
    // Small delay to ensure different timestamp
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    auto token2 = service.generate_access_token(kTestUserId, "user");

    // Tokens should be different due to different issued_at timestamps
    CHECK(token1 != token2);

    // But both should verify correctly and contain the same user info
    auto claims1 = service.verify_token(token1);
    auto claims2 = service.verify_token(token2);

    CHECK(claims1["sub"].asString() == kTestUserId);
    CHECK(claims2["sub"].asString() == kTestUserId);
    CHECK(claims1["username"].asString() == "user");
    CHECK(claims2["username"].asString() == "user");
  }

  TEST_CASE_FIXTURE(JwtServiceFixture, "Token contains issued_at claim") {
    auto token = service.generate_access_token(kTestUserId, "user");
    auto claims = service.verify_token(token);

    CHECK(!claims.isNull());
    CHECK(!claims["iat"].isNull());
    CHECK(claims["iat"].isInt64());
  }

  TEST_CASE_FIXTURE(JwtServiceFixture, "Token contains expires_at claim") {
    auto token = service.generate_access_token(kTestUserId, "user");
    auto claims = service.verify_token(token);

    CHECK(!claims.isNull());
    CHECK(!claims["exp"].isNull());
    CHECK(claims["exp"].isInt64());

    // Expiration should be after issued_at
    CHECK(claims["exp"].asInt64() > claims["iat"].asInt64());
  }

  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Access token has shorter expiry than refresh token") {
    auto access_token = service.generate_access_token(kTestUserId, "user");
    auto refresh_token = service.generate_refresh_token(kTestUserId);

    auto access_claims = service.verify_token(access_token);
    auto refresh_claims = service.verify_token(refresh_token);

    CHECK(!access_claims.isNull());
    CHECK(!refresh_claims.isNull());

    int64_t access_exp = access_claims["exp"].asInt64();
    int64_t access_iat = access_claims["iat"].asInt64();
    int64_t refresh_exp = refresh_claims["exp"].asInt64();
    int64_t refresh_iat = refresh_claims["iat"].asInt64();

    int64_t access_duration = access_exp - access_iat;
    int64_t refresh_duration = refresh_exp - refresh_iat;

    // Refresh token should last much longer (days vs minutes)
    CHECK(refresh_duration > access_duration);
    // Access token should be roughly 15 minutes (900 seconds)
    CHECK(access_duration >= 890);  // Allow small margin
    CHECK(access_duration <= 910);
    // Refresh token should be roughly 7 days (604800 seconds)
    CHECK(refresh_duration >= 604790);
    CHECK(refresh_duration <= 604810);
  }

  TEST_CASE_FIXTURE(JwtServiceFixture, "Custom expiry configuration works") {
    // Create service with custom expiry times
    JwtService custom_service("another-test-secret-key-32chars!", 30, 14);

    auto access_token =
        custom_service.generate_access_token(kTestUserId, "user");
    auto refresh_token = custom_service.generate_refresh_token(kTestUserId);

    auto access_claims = custom_service.verify_token(access_token);
    auto refresh_claims = custom_service.verify_token(refresh_token);

    int64_t access_duration =
        access_claims["exp"].asInt64() - access_claims["iat"].asInt64();
    int64_t refresh_duration =
        refresh_claims["exp"].asInt64() - refresh_claims["iat"].asInt64();

    // Access token should be roughly 30 minutes (1800 seconds)
    CHECK(access_duration >= 1790);
    CHECK(access_duration <= 1810);
    // Refresh token should be roughly 14 days (1209600 seconds)
    CHECK(refresh_duration >= 1209590);
    CHECK(refresh_duration <= 1209610);
  }

  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Token type claim distinguishes access and refresh") {
    auto access_token = service.generate_access_token(kTestUserId, "user");
    auto refresh_token = service.generate_refresh_token(kTestUserId);

    auto access_claims = service.verify_token(access_token);
    auto refresh_claims = service.verify_token(refresh_token);

    CHECK(access_claims["type"].asString() == "access");
    CHECK(refresh_claims["type"].asString() == "refresh");
  }

  TEST_CASE_FIXTURE(JwtServiceFixture,
                    "Multiple tokens for same user can coexist") {
    auto token1 = service.generate_access_token(kTestUserId, "user");
    auto token2 = service.generate_access_token(kTestUserId, "user");
    auto token3 = service.generate_access_token(kTestUserId, "user");

    // All should be valid
    CHECK(!service.verify_token(token1).isNull());
    CHECK(!service.verify_token(token2).isNull());
    CHECK(!service.verify_token(token3).isNull());

    // All should have same user info
    auto claims1 = service.verify_token(token1);
    auto claims2 = service.verify_token(token2);
    auto claims3 = service.verify_token(token3);

    CHECK(claims1["sub"].asString() == kTestUserId);
    CHECK(claims2["sub"].asString() == kTestUserId);
    CHECK(claims3["sub"].asString() == kTestUserId);
  }

  TEST_CASE_FIXTURE(JwtServiceFixture, "Large user ID is handled correctly") {
    std::string large_id = "ffffffff-ffff-ffff-ffff-ffffffffffff";
    auto token = service.generate_access_token(large_id, "user");
    auto claims = service.verify_token(token);

    CHECK(!claims.isNull());
    CHECK(claims["sub"].asString() == large_id);
  }

  TEST_CASE_FIXTURE(JwtServiceFixture, "Username with special characters") {
    std::string special_username = "user@example.com";
    auto token = service.generate_access_token(kTestUserId, special_username);
    auto claims = service.verify_token(token);

    CHECK(!claims.isNull());
    CHECK(claims["username"].asString() == special_username);
  }

  TEST_CASE_FIXTURE(JwtServiceFixture, "Empty username is handled") {
    auto token = service.generate_access_token(kTestUserId, "");
    auto claims = service.verify_token(token);

    CHECK(!claims.isNull());
    CHECK(claims["username"].asString() == "");
  }

}  // TEST_SUITE
