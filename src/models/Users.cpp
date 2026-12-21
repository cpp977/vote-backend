/**
 *
 *  Users.cpp
 *  This file is manually created to represent the authentication user.
 */

#include "vote-backend/models/Users.hpp"

#include <drogon/utils/Utilities.h>

#include <string>

#include "vote-backend/utils/UserRole.hpp"

using namespace drogon;
using namespace drogon::orm;
using namespace drogon_model::vote;

const std::string Users::Cols::_id = "\"id\"";
const std::string Users::Cols::_username = "\"username\"";
const std::string Users::Cols::_email = "\"email\"";
const std::string Users::Cols::_password_hash = "\"password_hash\"";
const std::string Users::Cols::_birth_year = "\"birth_year\"";
const std::string Users::Cols::_gender = "\"gender\"";
const std::string Users::Cols::_nationality = "\"nationality\"";
const std::string Users::Cols::_created_at = "\"created_at\"";
const std::string Users::Cols::_updated_at = "\"updated_at\"";
const std::string Users::Cols::_role = "\"role\"";
const std::string Users::primaryKeyName = "id";
const bool Users::hasPrimaryKey = true;
const std::string Users::tableName = "\"users\"";

const std::vector<typename Users::MetaData> Users::metaData_ = {
    {"id", "std::string", "uuid", 36, 1, 1, 1},
    {"username", "std::string", "text", 0, 0, 0, 1},
    {"email", "std::string", "text", 0, 0, 0, 1},
    {"password_hash", "std::string", "text", 0, 0, 0, 1},
    {"birth_year", "int", "integer", 4, 0, 0, 0},
    {"gender", "std::string", "character", 1, 0, 0, 0},
    {"nationality", "std::string", "character varying", 100, 0, 0, 0},
    {"created_at", "::trantor::Date", "timestamp with time zone", 0, 0, 0, 1},
    {"updated_at", "::trantor::Date", "timestamp with time zone", 0, 0, 0, 1},
    {"role", "std::string", "user_role", 0, 0, 0, 1}};
const std::string& Users::getColumnName(size_t index) noexcept(false) {
  assert(index < metaData_.size());
  return metaData_[index].colName_;
}

Users::Users(const Row& r, const ssize_t indexOffset) noexcept {
  if (indexOffset < 0) {
    if (!r["id"].isNull()) {
      id_ = std::make_shared<std::string>(r["id"].as<std::string>());
    }
    if (!r["username"].isNull()) {
      username_ =
          std::make_shared<std::string>(r["username"].as<std::string>());
    }
    if (!r["email"].isNull()) {
      email_ = std::make_shared<std::string>(r["email"].as<std::string>());
    }
    if (!r["password_hash"].isNull()) {
      passwordHash_ =
          std::make_shared<std::string>(r["password_hash"].as<std::string>());
    }
    if (!r["birth_year"].isNull()) {
      birthYear_ = std::make_shared<int>(r["birth_year"].as<int>());
    }
    if (!r["gender"].isNull()) {
      gender_ = std::make_shared<std::string>(r["gender"].as<std::string>());
    }
    if (!r["nationality"].isNull()) {
      nationality_ =
          std::make_shared<std::string>(r["nationality"].as<std::string>());
    }
    if (!r["created_at"].isNull()) {
      auto timeStr = r["created_at"].as<std::string>();
      struct tm stm;
      memset(&stm, 0, sizeof(stm));
      auto p = strptime(timeStr.c_str(), "%Y-%m-%d %H:%M:%S", &stm);
      time_t t = mktime(&stm);
      size_t decimalNum = 0;
      if (p) {
        if (*p == '.') {
          std::string decimals(p + 1, &timeStr[timeStr.length()]);
          while (decimals.length() < 6) {
            decimals += "0";
          }
          decimalNum = (size_t)atol(decimals.c_str());
        }
        createdAt_ =
            std::make_shared<::trantor::Date>(t * 1000000 + decimalNum);
      }
    }
    if (!r["updated_at"].isNull()) {
      auto timeStr = r["updated_at"].as<std::string>();
      struct tm stm;
      memset(&stm, 0, sizeof(stm));
      auto p = strptime(timeStr.c_str(), "%Y-%m-%d %H:%M:%S", &stm);
      time_t t = mktime(&stm);
      size_t decimalNum = 0;
      if (p) {
        if (*p == '.') {
          std::string decimals(p + 1, &timeStr[timeStr.length()]);
          while (decimals.length() < 6) {
            decimals += "0";
          }
          decimalNum = (size_t)atol(decimals.c_str());
        }
        updatedAt_ =
            std::make_shared<::trantor::Date>(t * 1000000 + decimalNum);
      }
    }
    if (!r["role"].isNull()) {
      role_ = std::make_shared<std::string>(r["role"].as<std::string>());
    }
  } else {
    size_t offset = (size_t)indexOffset;
    if (offset + 10 > r.size()) {
      LOG_FATAL << "Invalid SQL result for this model";
      return;
    }
    size_t index;
    index = offset + 0;
    if (!r[index].isNull()) {
      id_ = std::make_shared<std::string>(r[index].as<std::string>());
    }
    index = offset + 1;
    if (!r[index].isNull()) {
      username_ = std::make_shared<std::string>(r[index].as<std::string>());
    }
    index = offset + 2;
    if (!r[index].isNull()) {
      email_ = std::make_shared<std::string>(r[index].as<std::string>());
    }
    index = offset + 3;
    if (!r[index].isNull()) {
      passwordHash_ = std::make_shared<std::string>(r[index].as<std::string>());
    }
    index = offset + 4;
    if (!r[index].isNull()) {
      birthYear_ = std::make_shared<int>(r[index].as<int>());
    }
    index = offset + 5;
    if (!r[index].isNull()) {
      gender_ = std::make_shared<std::string>(r[index].as<std::string>());
    }
    index = offset + 6;
    if (!r[index].isNull()) {
      nationality_ = std::make_shared<std::string>(r[index].as<std::string>());
    }
    index = offset + 7;
    if (!r[index].isNull()) {
      auto timeStr = r[index].as<std::string>();
      struct tm stm;
      memset(&stm, 0, sizeof(stm));
      auto p = strptime(timeStr.c_str(), "%Y-%m-%d %H:%M:%S", &stm);
      time_t t = mktime(&stm);
      size_t decimalNum = 0;
      if (p) {
        if (*p == '.') {
          std::string decimals(p + 1, &timeStr[timeStr.length()]);
          while (decimals.length() < 6) {
            decimals += "0";
          }
          decimalNum = (size_t)atol(decimals.c_str());
        }
        createdAt_ =
            std::make_shared<::trantor::Date>(t * 1000000 + decimalNum);
      }
    }
    index = offset + 8;
    if (!r[index].isNull()) {
      auto timeStr = r[index].as<std::string>();
      struct tm stm;
      memset(&stm, 0, sizeof(stm));
      auto p = strptime(timeStr.c_str(), "%Y-%m-%d %H:%M:%S", &stm);
      time_t t = mktime(&stm);
      size_t decimalNum = 0;
      if (p) {
        if (*p == '.') {
          std::string decimals(p + 1, &timeStr[timeStr.length()]);
          while (decimals.length() < 6) {
            decimals += "0";
          }
          decimalNum = (size_t)atol(decimals.c_str());
        }
        updatedAt_ =
            std::make_shared<::trantor::Date>(t * 1000000 + decimalNum);
      }
    }
    index = offset + 9;
    if (!r[index].isNull()) {
      role_ = std::make_shared<std::string>(r[index].as<std::string>());
    }
  }
}

Users::Users(const Json::Value& pJson) noexcept(false) {
  if (pJson.isMember("id")) {
    dirtyFlag_[0] = true;
    if (!pJson["id"].isNull()) {
      id_ = std::make_shared<std::string>(pJson["id"].asString());
    }
  }
  if (pJson.isMember("username")) {
    dirtyFlag_[1] = true;
    if (!pJson["username"].isNull()) {
      username_ = std::make_shared<std::string>(pJson["username"].asString());
    }
  }
  if (pJson.isMember("email")) {
    dirtyFlag_[2] = true;
    if (!pJson["email"].isNull()) {
      email_ = std::make_shared<std::string>(pJson["email"].asString());
    }
  }
  if (pJson.isMember("password_hash")) {
    dirtyFlag_[3] = true;
    if (!pJson["password_hash"].isNull()) {
      passwordHash_ =
          std::make_shared<std::string>(pJson["password_hash"].asString());
    }
  }
  if (pJson.isMember("birth_year")) {
    dirtyFlag_[4] = true;
    if (!pJson["birth_year"].isNull()) {
      birthYear_ = std::make_shared<int>(pJson["birth_year"].asInt());
    }
  }
  if (pJson.isMember("gender")) {
    dirtyFlag_[5] = true;
    if (!pJson["gender"].isNull()) {
      gender_ = std::make_shared<std::string>(pJson["gender"].asString());
    }
  }
  if (pJson.isMember("nationality")) {
    dirtyFlag_[6] = true;
    if (!pJson["nationality"].isNull()) {
      nationality_ =
          std::make_shared<std::string>(pJson["nationality"].asString());
    }
  }
  if (pJson.isMember("created_at")) {
    dirtyFlag_[7] = true;
    if (!pJson["created_at"].isNull()) {
      auto timeStr = pJson["created_at"].asString();
      struct tm stm;
      memset(&stm, 0, sizeof(stm));
      auto p = strptime(timeStr.c_str(), "%Y-%m-%d %H:%M:%S", &stm);
      time_t t = mktime(&stm);
      size_t decimalNum = 0;
      if (p) {
        if (*p == '.') {
          std::string decimals(p + 1, &timeStr[timeStr.length()]);
          while (decimals.length() < 6) {
            decimals += "0";
          }
          decimalNum = (size_t)atol(decimals.c_str());
        }
        createdAt_ =
            std::make_shared<::trantor::Date>(t * 1000000 + decimalNum);
      }
    }
  }
  if (pJson.isMember("updated_at")) {
    dirtyFlag_[8] = true;
    if (!pJson["updated_at"].isNull()) {
      auto timeStr = pJson["updated_at"].asString();
      struct tm stm;
      memset(&stm, 0, sizeof(stm));
      auto p = strptime(timeStr.c_str(), "%Y-%m-%d %H:%M:%S", &stm);
      time_t t = mktime(&stm);
      size_t decimalNum = 0;
      if (p) {
        if (*p == '.') {
          std::string decimals(p + 1, &timeStr[timeStr.length()]);
          while (decimals.length() < 6) {
            decimals += "0";
          }
          decimalNum = (size_t)atol(decimals.c_str());
        }
        updatedAt_ =
            std::make_shared<::trantor::Date>(t * 1000000 + decimalNum);
      }
    }
  }
  if (pJson.isMember("role")) {
    dirtyFlag_[9] = true;
    if (!pJson["role"].isNull()) {
      role_ = std::make_shared<std::string>(pJson["role"].asString());
    }
  }
}

void Users::updateByJson(const Json::Value& pJson) noexcept(false) {
  if (pJson.isMember("id")) {
    dirtyFlag_[0] = true;
    if (!pJson["id"].isNull()) {
      id_ = std::make_shared<std::string>(pJson["id"].asString());
    }
  }
  if (pJson.isMember("username")) {
    dirtyFlag_[1] = true;
    if (!pJson["username"].isNull()) {
      username_ = std::make_shared<std::string>(pJson["username"].asString());
    }
  }
  if (pJson.isMember("email")) {
    dirtyFlag_[2] = true;
    if (!pJson["email"].isNull()) {
      email_ = std::make_shared<std::string>(pJson["email"].asString());
    }
  }
  if (pJson.isMember("password_hash")) {
    dirtyFlag_[3] = true;
    if (!pJson["password_hash"].isNull()) {
      passwordHash_ =
          std::make_shared<std::string>(pJson["password_hash"].asString());
    }
  }
  if (pJson.isMember("birth_year")) {
    dirtyFlag_[4] = true;
    if (!pJson["birth_year"].isNull()) {
      birthYear_ = std::make_shared<int>(pJson["birth_year"].asInt());
    }
  }
  if (pJson.isMember("gender")) {
    dirtyFlag_[5] = true;
    if (!pJson["gender"].isNull()) {
      gender_ = std::make_shared<std::string>(pJson["gender"].asString());
    }
  }
  if (pJson.isMember("nationality")) {
    dirtyFlag_[6] = true;
    if (!pJson["nationality"].isNull()) {
      nationality_ =
          std::make_shared<std::string>(pJson["nationality"].asString());
    }
  }
  if (pJson.isMember("created_at")) {
    dirtyFlag_[7] = true;
    if (!pJson["created_at"].isNull()) {
      auto timeStr = pJson["created_at"].asString();
      struct tm stm;
      memset(&stm, 0, sizeof(stm));
      auto p = strptime(timeStr.c_str(), "%Y-%m-%d %H:%M:%S", &stm);
      time_t t = mktime(&stm);
      size_t decimalNum = 0;
      if (p) {
        if (*p == '.') {
          std::string decimals(p + 1, &timeStr[timeStr.length()]);
          while (decimals.length() < 6) {
            decimals += "0";
          }
          decimalNum = (size_t)atol(decimals.c_str());
        }
        createdAt_ =
            std::make_shared<::trantor::Date>(t * 1000000 + decimalNum);
      }
    }
  }
  if (pJson.isMember("updated_at")) {
    dirtyFlag_[8] = true;
    if (!pJson["updated_at"].isNull()) {
      auto timeStr = pJson["updated_at"].asString();
      struct tm stm;
      memset(&stm, 0, sizeof(stm));
      auto p = strptime(timeStr.c_str(), "%Y-%m-%d %H:%M:%S", &stm);
      time_t t = mktime(&stm);
      size_t decimalNum = 0;
      if (p) {
        if (*p == '.') {
          std::string decimals(p + 1, &timeStr[timeStr.length()]);
          while (decimals.length() < 6) {
            decimals += "0";
          }
          decimalNum = (size_t)atol(decimals.c_str());
        }
        updatedAt_ =
            std::make_shared<::trantor::Date>(t * 1000000 + decimalNum);
      }
    }
  }
  if (pJson.isMember("role")) {
    dirtyFlag_[9] = true;
    if (!pJson["role"].isNull()) {
      role_ = std::make_shared<std::string>(pJson["role"].asString());
    }
  }
}

const std::string& Users::getValueOfId() const noexcept {
  static const std::string defaultValue = std::string();
  if (id_) return *id_;
  return defaultValue;
}
const std::shared_ptr<std::string>& Users::getId() const noexcept {
  return id_;
}
void Users::setId(const std::string& pId) noexcept {
  id_ = std::make_shared<std::string>(pId);
  dirtyFlag_[0] = true;
}
const typename Users::PrimaryKeyType& Users::getPrimaryKey() const {
  assert(id_);
  return *id_;
}

const std::string& Users::getValueOfUsername() const noexcept {
  static const std::string defaultValue = std::string();
  if (username_) return *username_;
  return defaultValue;
}
const std::shared_ptr<std::string>& Users::getUsername() const noexcept {
  return username_;
}
void Users::setUsername(const std::string& pUsername) noexcept {
  username_ = std::make_shared<std::string>(pUsername);
  dirtyFlag_[1] = true;
}
void Users::setUsername(std::string&& pUsername) noexcept {
  username_ = std::make_shared<std::string>(std::move(pUsername));
  dirtyFlag_[1] = true;
}

const std::string& Users::getValueOfEmail() const noexcept {
  static const std::string defaultValue = std::string();
  if (email_) return *email_;
  return defaultValue;
}
const std::shared_ptr<std::string>& Users::getEmail() const noexcept {
  return email_;
}
void Users::setEmail(const std::string& pEmail) noexcept {
  email_ = std::make_shared<std::string>(pEmail);
  dirtyFlag_[2] = true;
}
void Users::setEmail(std::string&& pEmail) noexcept {
  email_ = std::make_shared<std::string>(std::move(pEmail));
  dirtyFlag_[2] = true;
}

const std::string& Users::getValueOfPasswordHash() const noexcept {
  static const std::string defaultValue = std::string();
  if (passwordHash_) return *passwordHash_;
  return defaultValue;
}
const std::shared_ptr<std::string>& Users::getPasswordHash() const noexcept {
  return passwordHash_;
}
void Users::setPasswordHash(const std::string& pPasswordHash) noexcept {
  passwordHash_ = std::make_shared<std::string>(pPasswordHash);
  dirtyFlag_[3] = true;
}
void Users::setPasswordHash(std::string&& pPasswordHash) noexcept {
  passwordHash_ = std::make_shared<std::string>(std::move(pPasswordHash));
  dirtyFlag_[3] = true;
}

const int& Users::getValueOfBirthYear() const noexcept {
  static const int defaultValue = int();
  if (birthYear_) return *birthYear_;
  return defaultValue;
}
const std::shared_ptr<int>& Users::getBirthYear() const noexcept {
  return birthYear_;
}
void Users::setBirthYear(const int& pBirthYear) noexcept {
  birthYear_ = std::make_shared<int>(pBirthYear);
  dirtyFlag_[4] = true;
}

const std::string& Users::getValueOfGender() const noexcept {
  static const std::string defaultValue = std::string();
  if (gender_) return *gender_;
  return defaultValue;
}
const std::shared_ptr<std::string>& Users::getGender() const noexcept {
  return gender_;
}
void Users::setGender(const std::string& pGender) noexcept {
  gender_ = std::make_shared<std::string>(pGender);
  dirtyFlag_[5] = true;
}
void Users::setGender(std::string&& pGender) noexcept {
  gender_ = std::make_shared<std::string>(std::move(pGender));
  dirtyFlag_[5] = true;
}

const std::string& Users::getValueOfNationality() const noexcept {
  static const std::string defaultValue = std::string();
  if (nationality_) return *nationality_;
  return defaultValue;
}
const std::shared_ptr<std::string>& Users::getNationality() const noexcept {
  return nationality_;
}
void Users::setNationality(const std::string& pNationality) noexcept {
  nationality_ = std::make_shared<std::string>(pNationality);
  dirtyFlag_[6] = true;
}
void Users::setNationality(std::string&& pNationality) noexcept {
  nationality_ = std::make_shared<std::string>(std::move(pNationality));
  dirtyFlag_[6] = true;
}

const ::trantor::Date& Users::getValueOfCreatedAt() const noexcept {
  static const ::trantor::Date defaultValue = ::trantor::Date();
  if (createdAt_) return *createdAt_;
  return defaultValue;
}
const std::shared_ptr<::trantor::Date>& Users::getCreatedAt() const noexcept {
  return createdAt_;
}
void Users::setCreatedAt(const ::trantor::Date& pCreatedAt) noexcept {
  createdAt_ = std::make_shared<::trantor::Date>(pCreatedAt);
  dirtyFlag_[7] = true;
}

const ::trantor::Date& Users::getValueOfUpdatedAt() const noexcept {
  static const ::trantor::Date defaultValue = ::trantor::Date();
  if (updatedAt_) return *updatedAt_;
  return defaultValue;
}
const std::shared_ptr<::trantor::Date>& Users::getUpdatedAt() const noexcept {
  return updatedAt_;
}
void Users::setUpdatedAt(const ::trantor::Date& pUpdatedAt) noexcept {
  updatedAt_ = std::make_shared<::trantor::Date>(pUpdatedAt);
  dirtyFlag_[8] = true;
}

const std::string& Users::getValueOfRole() const noexcept {
  static const std::string defaultValue = std::string();
  if (role_) return *role_;
  return defaultValue;
}
const std::shared_ptr<std::string>& Users::getRole() const noexcept {
  return role_;
}
void Users::setRole(const std::string& pRole) noexcept {
  role_ = std::make_shared<std::string>(pRole);
  dirtyFlag_[9] = true;
}
void Users::setRole(std::string&& pRole) noexcept {
  role_ = std::make_shared<std::string>(std::move(pRole));
  dirtyFlag_[9] = true;
}

void Users::updateId(const std::string& id) {}

const std::vector<std::string>& Users::insertColumns() noexcept {
  static const std::vector<std::string> inCols = {
      "username", "email",       "password_hash", "birth_year",
      "gender",   "nationality", "created_at",    "updated_at"};
  return inCols;
}

void Users::outputArgs(drogon::orm::internal::SqlBinder& binder) const {
  if (dirtyFlag_[1]) {
    if (getUsername()) {
      binder << getValueOfUsername();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[2]) {
    if (getEmail()) {
      binder << getValueOfEmail();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[3]) {
    if (getPasswordHash()) {
      binder << getValueOfPasswordHash();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[4]) {
    if (getBirthYear()) {
      binder << getValueOfBirthYear();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[5]) {
    if (getGender()) {
      binder << getValueOfGender();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[6]) {
    if (getNationality()) {
      binder << getValueOfNationality();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[7]) {
    if (getCreatedAt()) {
      binder << getValueOfCreatedAt();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[8]) {
    if (getUpdatedAt()) {
      binder << getValueOfUpdatedAt();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[9]) {
    if (getRole()) {
      binder << getValueOfRole();
    } else {
      binder << nullptr;
    }
  }
}

const std::vector<std::string> Users::updateColumns() const {
  std::vector<std::string> ret;
  if (dirtyFlag_[1]) {
    ret.push_back(getColumnName(1));
  }
  if (dirtyFlag_[2]) {
    ret.push_back(getColumnName(2));
  }
  if (dirtyFlag_[3]) {
    ret.push_back(getColumnName(3));
  }
  if (dirtyFlag_[4]) {
    ret.push_back(getColumnName(4));
  }
  if (dirtyFlag_[5]) {
    ret.push_back(getColumnName(5));
  }
  if (dirtyFlag_[6]) {
    ret.push_back(getColumnName(6));
  }
  if (dirtyFlag_[7]) {
    ret.push_back(getColumnName(7));
  }
  if (dirtyFlag_[8]) {
    ret.push_back(getColumnName(8));
  }
  if (dirtyFlag_[9]) {
    ret.push_back(getColumnName(9));
  }
  return ret;
}

void Users::updateArgs(drogon::orm::internal::SqlBinder& binder) const {
  if (dirtyFlag_[1]) {
    if (getUsername()) {
      binder << getValueOfUsername();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[2]) {
    if (getEmail()) {
      binder << getValueOfEmail();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[3]) {
    if (getPasswordHash()) {
      binder << getValueOfPasswordHash();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[4]) {
    if (getBirthYear()) {
      binder << getValueOfBirthYear();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[5]) {
    if (getGender()) {
      binder << getValueOfGender();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[6]) {
    if (getNationality()) {
      binder << getValueOfNationality();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[7]) {
    if (getCreatedAt()) {
      binder << getValueOfCreatedAt();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[8]) {
    if (getUpdatedAt()) {
      binder << getValueOfUpdatedAt();
    } else {
      binder << nullptr;
    }
  }
  if (dirtyFlag_[9]) {
    if (getRole()) {
      binder << getValueOfRole();
    } else {
      binder << nullptr;
    }
  }
}

Json::Value Users::toJson() const {
  Json::Value ret;
  if (getId()) {
    ret["id"] = getValueOfId();
  } else {
    ret["id"] = Json::Value();
  }
  if (getUsername()) {
    ret["username"] = getValueOfUsername();
  } else {
    ret["username"] = Json::Value();
  }
  if (getEmail()) {
    ret["email"] = getValueOfEmail();
  } else {
    ret["email"] = Json::Value();
  }
  // NOTE: password_hash is intentionally excluded from JSON serialization
  if (getBirthYear()) {
    ret["birth_year"] = getValueOfBirthYear();
  } else {
    ret["birth_year"] = Json::Value();
  }
  if (getGender()) {
    ret["gender"] = getValueOfGender();
  } else {
    ret["gender"] = Json::Value();
  }
  if (getNationality()) {
    ret["nationality"] = getValueOfNationality();
  } else {
    ret["nationality"] = Json::Value();
  }
  if (getCreatedAt()) {
    ret["created_at"] = getCreatedAt()->toDbStringLocal();
  } else {
    ret["created_at"] = Json::Value();
  }
  if (getUpdatedAt()) {
    ret["updated_at"] = getUpdatedAt()->toDbStringLocal();
  } else {
    ret["updated_at"] = Json::Value();
  }
  if (getRole()) {
    ret["role"] = getValueOfRole();
    ret["is_admin"] =
        vote_backend::utils::has_legacy_admin_flag(getValueOfRole());
  } else {
    ret["role"] = Json::Value();
    ret["is_admin"] = Json::Value();
  }
  return ret;
}

std::string Users::toString() const { return toJson().toStyledString(); }

bool Users::validateJsonForCreation(const Json::Value& pJson,
                                    std::string& err) {
  if (pJson.isMember("id")) {
    if (!validJsonOfField(0, "id", pJson["id"], err, true)) return false;
  }
  if (pJson.isMember("username")) {
    if (!validJsonOfField(1, "username", pJson["username"], err, true))
      return false;
  } else {
    err = "The username column cannot be null";
    return false;
  }
  if (pJson.isMember("email")) {
    if (!validJsonOfField(2, "email", pJson["email"], err, true)) return false;
  } else {
    err = "The email column cannot be null";
    return false;
  }
  if (pJson.isMember("password_hash")) {
    if (!validJsonOfField(3, "password_hash", pJson["password_hash"], err,
                          true))
      return false;
  } else {
    err = "The password_hash column cannot be null";
    return false;
  }
  if (pJson.isMember("birth_year")) {
    if (!validJsonOfField(4, "birth_year", pJson["birth_year"], err, true))
      return false;
  }
  if (pJson.isMember("gender")) {
    if (!validJsonOfField(5, "gender", pJson["gender"], err, true))
      return false;
  }
  if (pJson.isMember("nationality")) {
    if (!validJsonOfField(6, "nationality", pJson["nationality"], err, true))
      return false;
  }
  if (pJson.isMember("role")) {
    if (!validJsonOfField(9, "role", pJson["role"], err, true)) return false;
  }
  return true;
}
bool Users::validateJsonForUpdate(const Json::Value& pJson, std::string& err) {
  if (pJson.isMember("id")) {
    if (!validJsonOfField(0, "id", pJson["id"], err, false)) return false;
  } else {
    err = "The value of primary key must be set in the json object for update";
    return false;
  }
  if (pJson.isMember("username")) {
    if (!validJsonOfField(1, "username", pJson["username"], err, false))
      return false;
  }
  if (pJson.isMember("email")) {
    if (!validJsonOfField(2, "email", pJson["email"], err, false)) return false;
  }
  if (pJson.isMember("password_hash")) {
    if (!validJsonOfField(3, "password_hash", pJson["password_hash"], err,
                          false))
      return false;
  }
  if (pJson.isMember("birth_year")) {
    if (!validJsonOfField(4, "birth_year", pJson["birth_year"], err, false))
      return false;
  }
  if (pJson.isMember("gender")) {
    if (!validJsonOfField(5, "gender", pJson["gender"], err, false))
      return false;
  }
  if (pJson.isMember("nationality")) {
    if (!validJsonOfField(6, "nationality", pJson["nationality"], err, false))
      return false;
  }
  if (pJson.isMember("role")) {
    if (!validJsonOfField(9, "role", pJson["role"], err, false)) return false;
  }
  return true;
}
bool Users::validJsonOfField(size_t index, const std::string& fieldName,
                             const Json::Value& pJson, std::string& err,
                             bool isForCreation) {
  switch (index) {
    case 0:
      if (pJson.isNull()) {
        err = "The " + fieldName + " column cannot be null";
        return false;
      }
      if (isForCreation) {
        err = "The automatic primary key cannot be set";
        return false;
      }
      if (!pJson.isString()) {
        err = "Type error in the " + fieldName + " field";
        return false;
      }
      break;
    case 1:
      if (pJson.isNull()) {
        err = "The " + fieldName + " column cannot be null";
        return false;
      }
      if (!pJson.isString()) {
        err = "Type error in the " + fieldName + " field";
        return false;
      }
      break;
    case 2:
      if (pJson.isNull()) {
        err = "The " + fieldName + " column cannot be null";
        return false;
      }
      if (!pJson.isString()) {
        err = "Type error in the " + fieldName + " field";
        return false;
      }
      break;
    case 3:
      if (pJson.isNull()) {
        err = "The " + fieldName + " column cannot be null";
        return false;
      }
      if (!pJson.isString()) {
        err = "Type error in the " + fieldName + " field";
        return false;
      }
      break;
    case 4:
      if (pJson.isNull()) {
        // Optional field
        return true;
      }
      if (!pJson.isInt()) {
        err = "Type error in the " + fieldName + " field";
        return false;
      }
      break;
    case 5:
      if (pJson.isNull()) {
        // Optional field
        return true;
      }
      if (!pJson.isString()) {
        err = "Type error in the " + fieldName + " field";
        return false;
      }
      if (pJson.asString() != "m" && pJson.asString() != "w" &&
          pJson.asString() != "d") {
        err = "gender must be one of 'm', 'w', 'd'";
        return false;
      }
      break;
    case 6:
      if (pJson.isNull()) {
        // Optional field
        return true;
      }
      if (!pJson.isString()) {
        err = "Type error in the " + fieldName + " field";
        return false;
      }
      break;
    case 9:
      if (pJson.isNull()) {
        err = "The " + fieldName + " column cannot be null";
        return false;
      }
      if (!pJson.isString()) {
        err = "Type error in the " + fieldName + " field";
        return false;
      }
      if (!vote_backend::utils::is_valid_user_role(pJson.asString())) {
        err = "role must be one of 'user', 'question_admin', 'super_admin'";
        return false;
      }
      break;
    default:
      err = "Internal error in the server";
      return false;
  }
  return true;
}
