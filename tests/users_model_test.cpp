#include <doctest/doctest.h>

#include <memory>
#include <string>

#include "vote-backend/models/Users.hpp"

// Simple test to verify doctest is working
TEST_CASE("basic sanity check") {
  CHECK(1 + 1 == 2);
  CHECK(true);
}

TEST_CASE("string operations") {
  std::string str = "Hello, World!";
  CHECK(str.length() == 13);
  CHECK(str.substr(0, 5) == "Hello");
}

TEST_CASE("smart pointer basics") {
  auto ptr = std::make_shared<int>(42);
  CHECK(ptr != nullptr);
  CHECK(*ptr == 42);
}

TEST_CASE("Users model stores and serializes an explicit role") {
  drogon_model::vote::Users user;
  user.setRole("question_admin");

  CHECK(user.getValueOfRole() == "question_admin");
  REQUIRE(user.getRole() != nullptr);
  CHECK(*user.getRole() == "question_admin");
  CHECK(user.toJson()["role"].asString() == "question_admin");
  REQUIRE(user.toJson()["is_admin"].isBool());
  CHECK_FALSE(user.toJson()["is_admin"].asBool());

  user.setRole("super_admin");
  CHECK(user.toJson()["is_admin"].asBool());
  user.setRole("user");
  CHECK_FALSE(user.toJson()["is_admin"].asBool());
}

TEST_CASE("Users model accepts only the three defined roles") {
  Json::Value json;
  json["username"] = "roleuser";
  json["email"] = "roleuser@example.com";
  json["password_hash"] = "not-a-real-password-hash";
  std::string error;

  for (const std::string role :
       {std::string("user"), std::string("question_admin"),
        std::string("super_admin")}) {
    json["role"] = role;
    CAPTURE(role);
    CHECK(drogon_model::vote::Users::validateJsonForCreation(json, error));
  }

  json["role"] = "root";
  CHECK_FALSE(drogon_model::vote::Users::validateJsonForCreation(json, error));
  CHECK(error.find("role must be one of") != std::string::npos);

  json["role"] = true;
  CHECK_FALSE(drogon_model::vote::Users::validateJsonForCreation(json, error));
}