#include "vote-backend/controllers/QuestionController.hpp"

#include <drogon/HttpAppFramework.h>
#include <drogon/HttpResponse.h>
#include <drogon/drogon.h>
#include <drogon/orm/DbClient.h>
#include <drogon/orm/Exception.h>
#include <drogon/orm/Mapper.h>
#include <drogon/utils/Utilities.h>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <json/json.h>
#include <trantor/utils/Logger.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

#include "vote-backend/models/AnswerOptions.hpp"
#include "vote-backend/models/Questions.hpp"
#include "vote-backend/utils/BirthYearBucketer.hpp"
#include "vote-backend/utils/Config.hpp"
#include "vote-backend/utils/ErrorResponse.hpp"
#include "vote-backend/utils/Nationality.hpp"
#include "vote-backend/utils/Region.hpp"
#include "vote-backend/utils/UserIdHash.hpp"

using drogon::orm::DrogonDbException;
using drogon::orm::Result;
using namespace drogon;
using namespace drogon_model::vote;

namespace {
// Columns allowed in an ORDER BY clause (whitelisted to prevent SQL injection
// via the `sort` query parameter).
const std::set<std::string> kSortableColumns = {
    "id", "text", "category_id", "language", "min_age", "created_at"};

// Serializes the nullable questions.category_id column. A question may be
// filed without a category, in which case a question admin or super admin
// assigns one while approving it; such a question reports `null` (the client
// renders that as "Uncategorized") instead of a number.
Json::Value categoryIdToJson(const drogon::orm::Field& field) {
  if (field.isNull()) {
    return Json::Value(Json::nullValue);
  }
  return Json::Value(static_cast<Json::Int64>(field.as<long long>()));
}

// Maximum number of answer options a question may carry. Mirrors
// kMaxAnswerOptions in the client (lib/utils/constants.dart).
constexpr size_t kMaxAnswerOptions = 50;

// Strips leading and trailing whitespace.
std::string trimText(const std::string& text) {
  const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
  const auto begin = std::find_if(text.begin(), text.end(), notSpace);
  const auto end = std::find_if(text.rbegin(), text.rend(), notSpace).base();
  return begin < end ? std::string(begin, end) : std::string();
}

// Appends the `id`, `text` rows of an answer_options query to an existing
// "answer_options" JSON array. `questionId` is the question the rows belong to.
void appendAnswerOptions(Json::Value& array, const drogon::orm::Result& rows,
                         int64_t questionId) {
  for (const auto& row : rows) {
    Json::Value o;
    o["id"] = Json::Value(static_cast<Json::Int64>(row["id"].as<long long>()));
    o["question_id"] = Json::Value(static_cast<Json::Int64>(questionId));
    o["text"] = row["text"].as<std::string>();
    array.append(o);
  }
}

// Serializes the `id`, `text` rows of an answer_options query into the
// "answer_options" JSON array of a submission.
Json::Value answerOptionsToJson(const drogon::orm::Result& rows,
                                int64_t questionId) {
  Json::Value array(Json::arrayValue);
  appendAnswerOptions(array, rows, questionId);
  return array;
}

// Result of normalizing a JSON "answer_options" member.
struct AnswerOptions {
  // Client-facing message when `ok` is false.
  std::string error;
  // Option texts to store, in the order they were submitted.
  std::vector<std::string> texts;
  bool ok = false;
};

// Normalizes the JSON value of an "answer_options" member into the texts that
// are stored in the answer_options table. Every entry is either a string or an
// object carrying a "text" string; the texts are trimmed, blank entries are
// dropped and duplicates are removed (the first occurrence wins).
//
// An empty list is a valid result: a question may be filed without answer
// options, and a question admin or super admin completes them during approval.
AnswerOptions normalizeAnswerOptions(const Json::Value& value) {
  AnswerOptions out;
  if (!value.isArray()) {
    out.error = "Field 'answer_options' must be an array of strings or objects";
    return out;
  }
  // Guards against unreasonably large payloads.
  if (value.size() > kMaxAnswerOptions) {
    out.error = "Field 'answer_options' must not contain more than " +
                std::to_string(kMaxAnswerOptions) + " entries";
    return out;
  }
  std::set<std::string> seen;
  for (const auto& entry : value) {
    std::string text;
    if (entry.isString()) {
      text = entry.asString();
    } else if (entry.isObject() && entry.isMember("text") &&
               entry["text"].isString()) {
      text = entry["text"].asString();
    } else {
      out.error =
          "Each answer option must be a string or an object with a "
          "non-empty 'text' field";
      return out;
    }
    text = trimText(text);
    if (text.empty()) {
      continue;  // blank entries are dropped
    }
    if (seen.insert(text).second) {
      out.texts.push_back(std::move(text));
    }
  }
  out.ok = true;
  return out;
}

// Serialize a questions row (with the submission columns) to JSON.
Json::Value questionToJson(const drogon::orm::Row& row) {
  Json::Value q;
  q["id"] = Json::Value(static_cast<Json::Int64>(row["id"].as<long long>()));
  q["text"] = row["text"].as<std::string>();
  q["category_id"] = categoryIdToJson(row["category_id"]);
  q["language"] = row["language"].as<std::string>();
  q["min_age"] =
      Json::Value(static_cast<Json::Int64>(row["min_age"].as<long long>()));
  q["created_at"] = row["created_at"].as<std::string>();
  q["special_category"] = row["special_category"].as<std::string>();
  if (!row["submission_status"].isNull()) {
    q["submission_status"] = row["submission_status"].as<std::string>();
  }
  if (!row["submitted_by"].isNull()) {
    q["submitted_by"] = row["submitted_by"].as<std::string>();
  }
  return q;
}
}  // namespace

void QuestionController::getQuestionsWithCategories(
    const drogon::HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  std::string sql =
      "SELECT q.id, q.text, q.language, q.category_id, "
      "       q.min_age, q.created_at, "
      "       c.name AS category_name "
      "FROM questions q "
      "JOIN categories c ON q.category_id = c.id "
      "WHERE q.submission_status = 'approved'";

  dbClient->execSqlAsync(
      sql,
      [callbackPtr](const Result& r) {
        try {
          Json::Value arr(Json::arrayValue);
          for (const auto& row : r) {
            Json::Value q;
            q["id"] = Json::Value(
                static_cast<Json::Int64>(row.at("id").as<long long>()));
            q["text"] = row.at("text").as<std::string>();
            q["language"] = row.at("language").as<std::string>();
            q["category_id"] = Json::Value(static_cast<Json::Int64>(
                row.at("category_id").as<long long>()));
            q["category_name"] = row.at("category_name").as<std::string>();
            q["min_age"] = Json::Value(
                static_cast<Json::Int64>(row.at("min_age").as<long long>()));
            q["created_at"] = row.at("created_at").as<std::string>();
            arr.append(q);
          }
          (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format("getQuestionsWithCategories failed: {}",
                                   e.what());
          send_internal_server_error(*callbackPtr, e.what());
        }
      },
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("getQuestionsWithCategories DB error: {}",
                                 e.base().what());
        send_db_internal_server_error(*callbackPtr, e);
      });
}

void QuestionController::searchQuestions(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  // Get search term from query parameter
  std::string searchTerm = req->getParameter("q");

  std::string sql =
      "SELECT q.id, q.text, q.language, q.category_id, "
      "       c.name AS category_name, q.created_at "
      "FROM questions q "
      "JOIN categories c ON q.category_id = c.id "
      "WHERE q.text ILIKE $1 AND q.submission_status = 'approved' "
      "ORDER BY q.created_at DESC";

  dbClient->execSqlAsync(
      sql,
      [callbackPtr](const Result& r) {
        try {
          Json::Value arr(Json::arrayValue);
          for (const auto& row : r) {
            Json::Value q;
            q["id"] = Json::Value(
                static_cast<Json::Int64>(row.at("id").as<long long>()));
            q["text"] = row.at("text").as<std::string>();
            q["language"] = row.at("language").as<std::string>();
            q["category_id"] = Json::Value(static_cast<Json::Int64>(
                row.at("category_id").as<long long>()));
            q["category_name"] = row.at("category_name").as<std::string>();
            q["created_at"] = row.at("created_at").as<std::string>();
            arr.append(q);
          }
          (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format("searchQuestions failed: {}", e.what());
          send_internal_server_error(*callbackPtr, e.what());
        }
      },
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("searchQuestions DB error: {}",
                                 e.base().what());
        send_db_internal_server_error(*callbackPtr, e);
      },
      "%" + searchTerm + "%");
}

void QuestionController::getAnswerOptions(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& cb, int questionId) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  // Only approved questions have visible answer options.
  *dbClient
          << "SELECT id, submission_status FROM questions WHERE id = $1::bigint"
          << static_cast<int64_t>(questionId) >>
      [dbClient, callbackPtr](const Result& r) {
        if (r.empty()) {
          auto resp = HttpResponse::newHttpResponse();
          resp->setStatusCode(k404NotFound);
          (*callbackPtr)(resp);
          return;
        }
        if (r[0]["submission_status"].as<std::string>() != "approved") {
          auto resp = HttpResponse::newHttpResponse();
          resp->setStatusCode(k404NotFound);
          (*callbackPtr)(resp);
          return;
        }
        // Load the answer options.
        *dbClient << "SELECT id, question_id, text FROM answer_options "
                     "WHERE question_id = $1::bigint ORDER BY id"
                  << static_cast<int64_t>(r[0]["id"].as<long long>()) >>
            [callbackPtr](const Result& opts) {
              Json::Value arr(Json::arrayValue);
              for (const auto& row : opts) {
                Json::Value o;
                o["id"] = Json::Value(
                    static_cast<Json::Int64>(row["id"].as<long long>()));
                o["question_id"] = Json::Value(static_cast<Json::Int64>(
                    row["question_id"].as<long long>()));
                o["text"] = row["text"].as<std::string>();
                arr.append(o);
              }
              (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
            } >>
            [callbackPtr](const DrogonDbException& e) {
              LOG_ERROR << fmt::format("getAnswerOptions DB error: {}",
                                       e.base().what());
              send_db_internal_server_error(*callbackPtr, e);
            };
      } >>
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("getAnswerOptions DB error: {}",
                                 e.base().what());
        send_db_internal_server_error(*callbackPtr, e);
      };
}

void QuestionController::getAnswerOptionsWithAuth(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& cb, int questionId) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  std::string user_id = req->attributes()->get<std::string>("user_id");

  // Resolve the question and its visibility. Unapproved questions are
  // only visible to their submitter; everyone else gets 404.
  *dbClient << "SELECT id, submission_status, submitted_by "
               "FROM questions WHERE id = $1::bigint"
            << static_cast<int64_t>(questionId) >>
      [dbClient, callbackPtr, user_id](const Result& r) {
        if (r.empty()) {
          auto resp = HttpResponse::newHttpResponse();
          resp->setStatusCode(k404NotFound);
          (*callbackPtr)(resp);
          return;
        }
        const std::string status = r[0]["submission_status"].as<std::string>();
        bool owner = (!r[0]["submitted_by"].isNull() &&
                      r[0]["submitted_by"].as<std::string>() == user_id);
        if (status != "approved" && !owner) {
          auto resp = HttpResponse::newHttpResponse();
          resp->setStatusCode(k404NotFound);
          (*callbackPtr)(resp);
          return;
        }
        // Visible: load the answer options.
        *dbClient << "SELECT id, question_id, text FROM answer_options "
                     "WHERE question_id = $1::bigint ORDER BY id"
                  << static_cast<int64_t>(r[0]["id"].as<long long>()) >>
            [callbackPtr](const Result& opts) {
              Json::Value arr(Json::arrayValue);
              for (const auto& row : opts) {
                Json::Value o;
                o["id"] = Json::Value(
                    static_cast<Json::Int64>(row["id"].as<long long>()));
                o["question_id"] = Json::Value(static_cast<Json::Int64>(
                    row["question_id"].as<long long>()));
                o["text"] = row["text"].as<std::string>();
                arr.append(o);
              }
              (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
            } >>
            [callbackPtr](const DrogonDbException& e) {
              LOG_ERROR << fmt::format("getAnswerOptionsWithAuth DB error: {}",
                                       e.base().what());
              send_db_internal_server_error(*callbackPtr, e);
            };
      } >>
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("getAnswerOptionsWithAuth DB error: {}",
                                 e.base().what());
        send_db_internal_server_error(*callbackPtr, e);
      };
}

void QuestionController::getQuestionsByLanguage(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& cb,
    const std::string& language) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  std::string sql =
      "SELECT q.id, q.text, q.language, q.category_id, "
      "       c.name AS category_name "
      "FROM questions q "
      "JOIN categories c ON q.category_id = c.id "
      "WHERE q.language = $1 AND q.submission_status = 'approved'";

  dbClient->execSqlAsync(
      sql,
      [callbackPtr](const Result& r) {
        try {
          Json::Value arr(Json::arrayValue);
          for (const auto& row : r) {
            Json::Value q;
            q["id"] = Json::Value(
                static_cast<Json::Int64>(row.at("id").as<long long>()));
            q["text"] = row.at("text").as<std::string>();
            q["language"] = row.at("language").as<std::string>();
            q["category_id"] = Json::Value(static_cast<Json::Int64>(
                row.at("category_id").as<long long>()));
            q["category_name"] = row.at("category_name").as<std::string>();
            arr.append(q);
          }
          (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
        } catch (const std::exception& e) {
          LOG_ERROR << fmt::format("getQuestionsByLanguage failed: {}",
                                   e.what());
          send_internal_server_error(*callbackPtr, e.what());
        }
      },
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("getQuestionsByLanguage DB error: {}",
                                 e.base().what());
        send_db_internal_server_error(*callbackPtr, e);
      },
      language);
}

namespace {
// Validates a tag filter value for the given tag key. The allowed keys mirror
// exactly the tags the backend derives from the users table when an answer is
// submitted: gender, nationality, region, and the birth year normalized into
// an age-bucket range.
bool isValidStatsTagValue(const std::string& key, const std::string& value) {
  if (key == "gender") {
    // Mirrors the CHECK constraint on users.gender.
    return value == "m" || value == "w" || value == "d";
  }
  if (key == "nationality") {
    // ISO 3166-1 alpha-2 country code (case-insensitive); the caller
    // normalizes the value to uppercase before storing it in the filter.
    return vote_backend::utils::is_valid_nationality(value);
  }
  if (key == "region") {
    // ISO 3166-2 subdivision code (case-insensitive); the caller normalizes
    // the value to uppercase before storing it in the filter.
    return vote_backend::utils::is_valid_region(value);
  }
  if (key == "age_bucket") {
    // Bucket labels have the form "<start>-<end>" with non-negative integers.
    const auto dash = value.find('-');
    if (dash == std::string::npos || dash == 0 || dash + 1 >= value.size()) {
      return false;
    }
    const std::string start = value.substr(0, dash);
    const std::string end = value.substr(dash + 1);
    const bool digits =
        std::all_of(start.begin(), start.end(),
                    [](char c) {
                      return std::isdigit(static_cast<unsigned char>(c));
                    }) &&
        std::all_of(end.begin(), end.end(), [](char c) {
          return std::isdigit(static_cast<unsigned char>(c));
        });
    return digits && std::stoll(start) <= std::stoll(end);
  }
  return false;
}
}  // namespace

void QuestionController::getStats(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& cb, int questionId) {
  // Optional tag filtering via individual query parameters, e.g.
  // ?gender=m&age_bucket=25-29. Every parameter is optional and maps to one
  // of the tags the backend derives from the users table when an answer is
  // submitted; unknown query parameters are ignored, invalid values yield
  // 400.
  Json::Value tags_filter(Json::objectValue);
  const auto add_tag_filter = [&](const char* param_name,
                                  const char* tag_key) -> bool {
    const std::string value = req->getParameter(param_name);
    if (value.empty()) {
      return true;  // parameter absent or empty: do not filter on this tag
    }
    // Nationality / region are normalized (e.g. "de" -> "DE",
    // "de-be" -> "DE-BE") so the containment filter matches the canonical
    // form stored in user_answers.tags.
    std::string normalized = value;
    if (std::string(tag_key) == "nationality") {
      normalized = vote_backend::utils::normalize_nationality(value);
    } else if (std::string(tag_key) == "region") {
      normalized = vote_backend::utils::normalize_region(value);
    }
    if (!isValidStatsTagValue(tag_key, normalized)) {
      Json::Value err;
      err["error"] = fmt::format("Invalid value for tag filter '{}'", tag_key);
      auto resp = HttpResponse::newHttpJsonResponse(err);
      resp->setStatusCode(k400BadRequest);
      cb(resp);
      return false;
    }
    tags_filter[tag_key] = normalized;
    return true;
  };
  if (!add_tag_filter("gender", "gender") ||
      !add_tag_filter("nationality", "nationality") ||
      !add_tag_filter("region", "region") ||
      !add_tag_filter("age_bucket", "age_bucket")) {
    return;
  }
  const bool filter_tags = !tags_filter.empty();

  // Privacy threshold: statistics are reported as insufficient_data unless
  // at least stats_min_answers matching answers exist (decided in the result
  // handler based on the total returned by the query).
  const auto stats_cfg = load_stats_config();

  // NOTE: every placeholder is referenced exactly once — drogon's parameter
  // binding cannot handle a placeholder appearing multiple times in the SQL
  // text (libpq fails with "insufficient data left in message"). The
  // no-filter case therefore binds '{}' instead of NULL: the empty object is
  // contained in every object-shaped tags value, so it matches all answers.
  // The totals CTE guarantees exactly one result row carrying the grand
  // total of matching answers even when counts is empty; the LEFT JOIN then
  // yields NULL answer columns for that row.
  std::string sql =
      "WITH counts AS ("
      "  SELECT ao.id AS answer_id, ao.text AS answer_text, "
      "         COUNT(ua.id) AS cnt "
      "  FROM user_answers ua "
      "  JOIN answer_options ao ON ua.answer_id = ao.id "
      "  WHERE ua.question_id = $1 "
      "    AND (SELECT submission_status FROM questions WHERE id = $1) = "
      "'approved' "
      "    AND ua.tags @> $2::jsonb "
      "  GROUP BY ao.id, ao.text "
      "), totals AS ("
      "  SELECT COALESCE(SUM(cnt), 0)::bigint AS total FROM counts"
      ") "
      "SELECT t.total AS total_count, c.answer_id, c.answer_text, c.cnt "
      "FROM totals t "
      "LEFT JOIN counts c ON TRUE";

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  auto onResult = [callbackPtr,
                   min_answers = stats_cfg.min_answers](const Result& r) {
    // The first row always carries the grand total of matching answers; its
    // answer columns are NULL when nothing matched.
    const long long total = r[0]["total_count"].as<long long>();
    const bool enough = static_cast<long long>(min_answers) <= total;

    Json::Value ret;
    ret["status"] = enough ? "ok" : "insufficient_data";
    ret["message"] =
        enough ? ""
               : "Not enough responses to display statistics for this "
                 "filter.";
    Json::Value arr(Json::arrayValue);
    if (enough) {
      for (const auto& row : r) {
        if (row["answer_id"].isNull()) {
          continue;  // placeholder row from an empty counts CTE
        }
        Json::Value obj;
        obj["answer_id"] = Json::Value(
            static_cast<Json::Int64>(row.at("answer_id").as<long long>()));
        obj["answer_text"] =
            Json::Value(row.at("answer_text").as<std::string>());
        long long cnt = row.at("cnt").as<long long>();
        obj["count"] = Json::Value(static_cast<Json::UInt64>(cnt));
        double percent = total > 0 ? (static_cast<double>(cnt) * 100.0 /
                                      static_cast<double>(total))
                                   : 0.0;
        obj["percent"] = Json::Value(percent);
        arr.append(obj);
      }
    }
    ret["answers"] = arr;
    (*callbackPtr)(HttpResponse::newHttpJsonResponse(ret));
  };
  auto onError = [callbackPtr](const DrogonDbException& e) {
    LOG_ERROR << fmt::format("getStats DB error: {}", e.base().what());
    send_db_internal_server_error(*callbackPtr, e);
  };

  // Without a filter, bind '{}' — the empty object is contained in every
  // (object-shaped) tags value and therefore matches all answers. The
  // question id is bound as int64_t: drogon sends integral parameters in
  // binary format and Postgres infers $1 as bigint (question_id column), so
  // a 4-byte int would truncate the Bind message ("insufficient data left
  // in message").
  Json::StreamWriterBuilder builder;
  builder["indentation"] = "";
  const std::string tags_json =
      filter_tags ? Json::writeString(builder, tags_filter) : std::string("{}");
  dbClient->execSqlAsync(sql, onResult, onError,
                         static_cast<int64_t>(questionId), tags_json);
}

// ---------------------------------------------------------------------------
// GET /stats/meta
// ---------------------------------------------------------------------------
void QuestionController::getStatsMeta(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& cb) {
  (void)req;  // no request parameters

  const auto age_cfg = load_age_bucket_config();
  const auto stats_cfg = load_stats_config();

  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(cb));

  // Assembles the metadata document once the nationality / region values are
  // known. Age labels are generated from the configured bucket width, so
  // clients can always offer exactly the buckets the backend produces — even
  // when the width changes via config.json.
  const auto build_response =
      [callbackPtr,
       age_bucket_size = static_cast<Json::Int>(age_cfg.bucket_size),
       min_answers = static_cast<Json::Int>(stats_cfg.min_answers)](
          const std::vector<std::string>& nationalities,
          const std::vector<std::string>& regions) {
        Json::Value dimensions(Json::arrayValue);

        Json::Value gender(Json::objectValue);
        gender["key"] = "gender";
        Json::Value gender_values(Json::arrayValue);
        for (const char* g : {"m", "w", "d"}) {
          gender_values.append(g);
        }
        gender["values"] = gender_values;
        dimensions.append(gender);

        Json::Value age(Json::objectValue);
        age["key"] = "age_bucket";
        Json::Value age_values(Json::arrayValue);
        for (const auto& label :
             vote_backend::utils::age_bucket_labels(age_bucket_size)) {
          age_values.append(label);
        }
        age["values"] = age_values;
        dimensions.append(age);

        Json::Value nationality(Json::objectValue);
        nationality["key"] = "nationality";
        Json::Value nationality_values(Json::arrayValue);
        for (const auto& code : nationalities) {
          nationality_values.append(code);
        }
        nationality["values"] = nationality_values;
        dimensions.append(nationality);

        Json::Value region(Json::objectValue);
        region["key"] = "region";
        Json::Value region_values(Json::arrayValue);
        for (const auto& code : regions) {
          region_values.append(code);
        }
        region["values"] = region_values;
        dimensions.append(region);

        Json::Value ret;
        ret["age_bucket_size"] = age_bucket_size;
        ret["min_answers"] = min_answers;
        ret["dimensions"] = dimensions;
        (*callbackPtr)(HttpResponse::newHttpJsonResponse(ret));
      };

  // Advertise only normalized codes that actually occur among users, and
  // only those with at least `min_answers` occurrences so the filter sheet
  // does not offer segments that are guaranteed to be withheld by the
  // privacy threshold anyway. One query yields both dimension value lists;
  // each placeholder is referenced exactly once (drogon binding limitation).
  auto dbClient = app().getDbClient();
  auto onResult = [build_response](const Result& r) {
    std::vector<std::string> nationalities;
    std::vector<std::string> regions;
    nationalities.reserve(r.size());
    for (const auto& row : r) {
      const auto dim = row["dim"].as<std::string>();
      if (row["code"].isNull()) {
        continue;
      }
      if (dim == "nationality") {
        nationalities.push_back(row["code"].as<std::string>());
      } else {
        regions.push_back(row["code"].as<std::string>());
      }
    }
    build_response(nationalities, regions);
  };
  auto onError = [callbackPtr](const DrogonDbException& e) {
    LOG_ERROR << fmt::format("getStatsMeta DB error: {}", e.base().what());
    send_db_internal_server_error(*callbackPtr, e);
  };
  dbClient->execSqlAsync(
      "SELECT 'nationality' AS dim, nationality AS code "
      "FROM users WHERE nationality IS NOT NULL "
      "GROUP BY nationality HAVING COUNT(*) >= $1 "
      "UNION ALL "
      "SELECT 'region', region FROM users WHERE region IS NOT NULL "
      "GROUP BY region HAVING COUNT(*) >= $2",
      onResult, onError, static_cast<int64_t>(stats_cfg.min_answers),
      static_cast<int64_t>(stats_cfg.min_answers));
}

enum class FilterKind { Equal, GreaterEq, LessEq, ILike, InArray };

struct FilterDef {
  std::string jsonKey;  // key expected in the JSON payload
  std::string column;   // trusted, server-defined column name
  FilterKind kind;
  std::string castSuffix = "";  // e.g. "::int", "::timestamp"
  std::string nullValue = "";   // string repr. of the empty value; the WHERE
                                // clause is skipped when the value matches it
};

// Server-defined, not derived from user input -> safe from injection
static const std::vector<FilterDef> filters = {
    {.jsonKey = "language",
     .column = "q.language",
     .kind = FilterKind::Equal,
     .nullValue = ""},  // default: empty string -> skip WHERE clause
    {.jsonKey = "search",
     .column = "text",
     .kind = FilterKind::ILike,  // trigram-indexed column
     .nullValue = ""},           // default: empty string -> skip WHERE clause
    {.jsonKey = "categoryIds",
     .column = "category_id",
     .kind = FilterKind::InArray,
     .castSuffix = "::int[]",
     .nullValue = "[]"},  // default: empty list -> skip WHERE clause
    {.jsonKey = "age",
     .column = "min_age",
     .kind = FilterKind::LessEq,
     .castSuffix = "::int",
     .nullValue = ""},  // default (missing): skip WHERE clause; age=0 is a
                        // real filter (min_age <= 0 -> non-age-gated only)
};

// Returns a canonical string representation of a filter value. Strings are
// returned verbatim; other JSON values (e.g. arrays) are serialized compactly
// so that an empty array becomes "[]".
static std::string filterValueRepr(const Json::Value& value) {
  if (value.isString()) {
    return value.asString();
  }
  Json::StreamWriterBuilder builder;
  builder["indentation"] = "";
  return Json::writeString(builder, value);
}

void appendFilter(const FilterDef& f, const Json::Value& value,
                  std::string& sql, std::vector<std::string>& params,
                  int& idx) {
  // Skip the WHERE clause when the value equals the filter's null (empty)
  // value.
  if (filterValueRepr(value) == f.nullValue) {
    return;
  }

  switch (f.kind) {
    case FilterKind::Equal:
      sql += fmt::format(" AND {} = ${}{}", f.column, idx++, f.castSuffix);
      params.push_back(value.asString());
      break;

    case FilterKind::GreaterEq:
      sql += fmt::format(" AND {} >= ${}{}", f.column, idx++, f.castSuffix);
      params.push_back(value.asString());
      break;

    case FilterKind::LessEq:
      sql += fmt::format(" AND {} <= ${}{}", f.column, idx++, f.castSuffix);
      params.push_back(value.asString());
      break;

    case FilterKind::ILike:
      sql += fmt::format(" AND {} ILIKE ${}", f.column, idx++);
      // wildcard wrapping happens on the VALUE, not the SQL text
      params.push_back("%" + value.asString() + "%");
      break;

    case FilterKind::InArray: {
      // value is expected to be a JSON array, e.g. [1, 2, 5]
      std::vector<std::string> elems;
      for (const auto& v : value) elems.push_back(v.asString());

      sql += fmt::format(" AND {} = ANY(${}{})", f.column, idx++, f.castSuffix);
      // bind the whole list as a single Postgres array literal
      params.push_back(fmt::format("{{{}}}", fmt::join(elems, ",")));
      break;
    }
  }
}

namespace {
// Parse JSON body and extract pagination parameters.
// Returns false and calls callback with 400 if parsing fails.
bool parseSearchRequest(const HttpRequestPtr& req,
                        std::function<void(const HttpResponsePtr&)>&& callback,
                        Json::Value& outJson, int& outOffset, int& outLimit,
                        bool& outUnansweredOnly) {
  auto json = req->getJsonObject();
  if (!json) {
    const std::string& body = std::string(req->getBody());

    Json::CharReaderBuilder builder;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    Json::Value root;
    std::string errs;

    bool ok =
        reader->parse(body.data(), body.data() + body.size(), &root, &errs);

    if (!ok) {
      LOG_WARN << fmt::format("Invalid JSON in request body: {}", errs);
      LOG_WARN << fmt::format("Raw body was: {}", body);
    } else {
      LOG_WARN << fmt::format(
          "Body parsed independently but Drogon didn't recognize it as JSON "
          "(check Content-Type header: {})",
          req->getHeader("Content-Type"));
    }

    auto resp = HttpResponse::newHttpResponse();
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return false;
  }

  outJson = *json;
  outOffset = 0;
  outLimit = 50;

  if (outJson.isMember("offset")) {
    try {
      outOffset = outJson["offset"].asInt();
      if (outOffset < 0) outOffset = 0;
    } catch (const std::exception& e) {
      LOG_WARN << fmt::format("Invalid offset value, using default (0): {}",
                              e.what());
    }
  }

  if (outJson.isMember("limit")) {
    try {
      outLimit = outJson["limit"].asInt();
      if (outLimit < 0) outLimit = 50;
      if (outLimit > 1000) outLimit = 1000;
    } catch (const std::exception& e) {
      LOG_WARN << fmt::format("Invalid limit value, using default (50): {}",
                              e.what());
    }
  }

  // Optional unanswered_only parameter (default: false)
  outUnansweredOnly = false;
  if (outJson.isMember("unanswered_only")) {
    if (outJson["unanswered_only"].isBool()) {
      outUnansweredOnly = outJson["unanswered_only"].asBool();
    } else {
      LOG_WARN << "Invalid unanswered_only value, must be boolean, defaulting "
                  "to false";
    }
  }
  return true;
}

// Build the SQL query and parameters for search.
void buildSearchQuery(const Json::Value& json, int offset, int limit,
                      std::string& outSql,
                      std::vector<std::string>& outParams) {
  outSql =
      "SELECT q.id, q.text, q.language, q.category_id, q.special_category, "
      "q.min_age, c.name AS category_name FROM questions q "
      "LEFT JOIN categories c ON c.id = q.category_id AND c.language = "
      "q.language "
      "WHERE 1=1 AND q.submission_status = 'approved'";
  outParams.clear();
  int idx = 1;

  for (const auto& f : filters) {
    Json::Value value;
    if (json.isMember(f.jsonKey)) {
      value = json[f.jsonKey];
    } else if (f.kind == FilterKind::InArray) {
      value = Json::Value(Json::arrayValue);
    } else {
      value = Json::Value(f.nullValue);
    }
    appendFilter(f, value, outSql, outParams, idx);
  }

  outSql += " ORDER BY q.created_at DESC";

  if (limit > 0) {
    outSql += fmt::format(" LIMIT ${}", idx++);
    outParams.push_back(std::to_string(limit));
  }
  if (offset > 0) {
    outSql += fmt::format(" OFFSET ${}", idx++);
    outParams.push_back(std::to_string(offset));
  }
}

// Serializes one search-result row. `answered` is nullopt for the public
// endpoint, which does not expose the field at all. Returns nullopt and fills
// `err` when the row references a category that has no translation in the
// question's language — a data inconsistency that has to surface as 500
// instead of being reported as a missing category name.
//
// A question without a category is not an inconsistency: the category fields
// are then reported as null. Only approved questions without answers or
// category exist, and approving enforces both, so this is a defensive path for
// rows that were written before the invariant held.
std::optional<Json::Value> searchRowToJson(const drogon::orm::Row& row,
                                           std::optional<bool> answered,
                                           Json::Value& err) {
  const auto& category_id = row.at("category_id");
  const auto& category_name = row.at("category_name");
  if (!category_id.isNull() && category_name.isNull()) {
    LOG_ERROR << fmt::format(
        "Question {} (language {}) references category {} which has no "
        "translation in that language",
        row.at("id").as<long long>(), row.at("language").as<std::string>(),
        category_id.as<long long>());
    err["error"] =
        "Data inconsistency: a question references a category that is not "
        "available in the question's language";
    return std::nullopt;
  }
  Json::Value q;
  q["id"] = Json::Value(static_cast<Json::Int64>(row.at("id").as<long long>()));
  q["text"] = row.at("text").as<std::string>();
  q["language"] = row.at("language").as<std::string>();
  q["category_id"] = categoryIdToJson(category_id);
  q["category_name"] = category_name.isNull()
                           ? Json::Value(Json::nullValue)
                           : Json::Value(category_name.as<std::string>());
  q["special_category"] = row.at("special_category").as<std::string>();
  q["min_age"] =
      Json::Value(static_cast<Json::Int64>(row.at("min_age").as<long long>()));
  if (answered) {
    q["answered"] = Json::Value(*answered);
  }
  return q;
}

// Runs the second query of the authenticated search and reports which of the
// given questions the caller has already answered.
//
// question_user stores only an opaque hash of the (user, question) pair, and
// that hash is an HMAC keyed with a server-side secret. It therefore cannot be
// recomputed inside PostgreSQL, which is why the answered set is resolved in a
// second query instead of a JOIN. The hashes are computed here and bound as two
// array parameters; because a user's hash differs per question, matching both
// arrays is equivalent to matching each (question, hash) pair individually.
//
// The callback receives std::nullopt when the lookup failed, leaving the error
// response to the caller.
void fetchAnsweredIds(
    const std::vector<int64_t>& question_ids, const std::string& user_id,
    std::function<void(const std::optional<std::unordered_set<int64_t>>&)>&&
        cb) {
  if (question_ids.empty()) {
    cb(std::unordered_set<int64_t>{});
    return;
  }
  const auto& hasher = vote_backend::utils::user_id_hasher();
  std::string id_array = "{";
  std::string hash_array = "{";
  id_array.reserve(question_ids.size() * 8);
  hash_array.reserve(question_ids.size() * 68);  // 64 hex chars + quotes
  for (size_t i = 0; i < question_ids.size(); ++i) {
    if (i > 0) {
      id_array += ',';
      hash_array += ',';
    }
    id_array += std::to_string(question_ids[i]);
    // The hash is lowercase hex, so the quotes are purely defensive.
    hash_array += '"' + hasher.hash(user_id, question_ids[i]) + '"';
  }
  id_array += '}';
  hash_array += '}';

  auto dbClient = drogon::app().getDbClient();
  auto cbPtr = std::make_shared<
      std::function<void(const std::optional<std::unordered_set<int64_t>>&)>>(
      std::move(cb));

  *dbClient << "SELECT question_id FROM question_user "
               "WHERE question_id = ANY($1::bigint[]) "
               "AND hash_user_id = ANY($2::text[])"
            << id_array << hash_array >>
      [cbPtr](const Result& r) {
        std::unordered_set<int64_t> answered;
        answered.reserve(r.size());
        for (const auto& row : r) {
          answered.insert(row.at("question_id").as<long long>());
        }
        (*cbPtr)(answered);
      } >>
      [cbPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("search answered-lookup DB error: {}",
                                 e.base().what());
        (*cbPtr)(std::nullopt);
      };
}

// Serializes rows of an authenticated search, applying the offset/limit window
// that could not be pushed into SQL. When `unanswered_only` is set, answered
// rows are dropped *before* the window is applied, so offset/limit count only
// unanswered questions. Returns false once the request has been answered, so
// callers can stop.
bool respondWithSearchResults(
    const Result& rows, const std::unordered_set<int64_t>& answered_ids,
    int offset, int limit, bool unanswered_only,
    const std::function<void(const HttpResponsePtr&)>& callback) {
  Json::Value ret(Json::arrayValue);
  int skipped_for_offset = 0;
  for (const auto& row : rows) {
    const int64_t qid = row.at("id").as<long long>();
    const bool answered = answered_ids.count(qid) > 0;
    if (unanswered_only && answered) {
      continue;
    }
    Json::Value err;
    const auto q = searchRowToJson(row, answered, err);
    if (!q) {
      auto resp = HttpResponse::newHttpJsonResponse(err);
      resp->setStatusCode(k500InternalServerError);
      callback(resp);
      return false;
    }
    if (skipped_for_offset < offset) {
      ++skipped_for_offset;
      continue;
    }
    if (limit > 0 && static_cast<int>(ret.size()) >= limit) {
      break;
    }
    ret.append(*q);
  }
  callback(HttpResponse::newHttpJsonResponse(ret));
  return true;
}

// Execute search query and transform results to JSON.
//
// The public endpoint is a plain row conversion. For the authenticated
// endpoint the answered flag is resolved with a second query (see
// fetchAnsweredIds); no rows are dropped here, because the SQL LIMIT/OFFSET
// already describes exactly the requested page.
void executeSearchQuery(
    const std::string& sql, const std::vector<std::string>& params,
    std::function<void(const HttpResponsePtr&)>&& callback,
    const std::optional<std::string>& user_id = std::nullopt) {
  LOG_DEBUG << fmt::format("SQL: {} | params: [{}]", sql,
                           fmt::join(params, ", "));

  auto dbClientPtr = drogon::app().getDbClient();
  auto binder = *dbClientPtr << sql;

  for (const auto& p : params) binder << p;

  binder >> [callback, user_id](const Result& result) {
    if (!user_id) {
      // Public endpoint - simple transformation
      Json::Value ret;
      for (const auto& row : result) {
        Json::Value err;
        const auto q = searchRowToJson(row, std::nullopt, err);
        if (!q) {
          auto resp = HttpResponse::newHttpJsonResponse(err);
          resp->setStatusCode(k500InternalServerError);
          callback(resp);
          return;
        }
        ret.append(*q);
      }
      callback(HttpResponse::newHttpJsonResponse(ret));
      return;
    }

    // Authenticated endpoint: annotate each row with the answered flag.
    std::vector<int64_t> question_ids;
    question_ids.reserve(result.size());
    for (const auto& row : result) {
      question_ids.push_back(row.at("id").as<long long>());
    }

    auto callbackPtr =
        std::make_shared<std::function<void(const HttpResponsePtr&)>>(
            std::move(callback));
    fetchAnsweredIds(
        question_ids, *user_id,
        [callbackPtr, result](
            const std::optional<std::unordered_set<int64_t>>& answered_ids) {
          if (!answered_ids) {
            Json::Value err;
            err["error"] = "database error";
            auto resp = HttpResponse::newHttpJsonResponse(err);
            resp->setStatusCode(k500InternalServerError);
            (*callbackPtr)(resp);
            return;
          }
          // The page is already correct; offset/limit are 0 so that nothing is
          // skipped and every row of the result is serialized.
          respondWithSearchResults(result, *answered_ids, 0, 0, false,
                                   *callbackPtr);
        });
  } >> [callback](const drogon::orm::DrogonDbException& e) {
    Json::Value err;
    err["error"] = e.base().what();
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k500InternalServerError);
    callback(resp);
  };
}

// Window bounds for the unanswered-only search. The search result is filtered
// in C++ (see fetchAnsweredIds), so the database cannot skip the answered
// questions for us and the fetched window has to be widened until it holds
// enough *unanswered* rows. These bounds keep that loop bounded.
constexpr int kMinUnansweredWindow = 100;
constexpr int kMaxUnansweredWindow = 5000;

// Executes the search for the authenticated endpoint when `unanswered_only`
// is requested.
//
// Because the answered questions are filtered out after the query, a plain
// LIMIT/OFFSET would paginate the wrong set: the database would count answered
// rows towards `offset`, so a page could come back empty or short even though
// plenty of unanswered questions exist further down. Instead we keep fetching
// a growing window (starting at offset+limit) from the beginning of the
// ordered result until it contains enough unanswered rows to serve the
// requested page, and only then apply offset/limit to the filtered set.
void executeUnansweredSearch(
    const Json::Value& json, const std::string& user_id, int offset, int limit,
    std::function<void(const HttpResponsePtr&)>&& callback) {
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  // Number of unanswered rows required to serve the requested page.
  const int required = (limit > 0) ? offset + limit : kMaxUnansweredWindow;

  // Self-referencing continuation: widens the window and queries again until
  // enough unanswered rows were collected.
  auto fetch = std::make_shared<std::function<void(int)>>();
  *fetch = [json, user_id, offset, limit, required, callbackPtr,
            fetch](int window) {
    std::string sql;
    std::vector<std::string> params;
    // Always fetch from the start: offset/limit are applied to the filtered
    // result below, never by the database.
    buildSearchQuery(json, 0, window, sql, params);

    LOG_DEBUG << fmt::format(
        "unanswered search SQL: {} | params: [{}] | window: {}", sql,
        fmt::join(params, ", "), window);

    auto dbClient = drogon::app().getDbClient();
    auto binder = *dbClient << sql;
    for (const auto& p : params) binder << p;

    binder >> [json, user_id, offset, limit, required, callbackPtr, fetch,
               window](const Result& result) {
      std::vector<int64_t> question_ids;
      question_ids.reserve(result.size());
      for (const auto& row : result) {
        question_ids.push_back(row.at("id").as<long long>());
      }

      fetchAnsweredIds(
          question_ids, user_id,
          [callbackPtr, fetch, result, required, offset, limit,
           window](const std::optional<std::unordered_set<int64_t>>& answered) {
            if (!answered) {
              Json::Value err;
              err["error"] = "database error";
              auto resp = HttpResponse::newHttpJsonResponse(err);
              resp->setStatusCode(k500InternalServerError);
              (*callbackPtr)(resp);
              return;
            }
            const int unanswered_count = static_cast<int>(result.size()) -
                                         static_cast<int>(answered->size());
            // A window that was not filled completely means the ordered
            // result set is exhausted, so no wider fetch can help.
            const bool exhausted = static_cast<int>(result.size()) < window;

            if (unanswered_count < required && !exhausted &&
                window < kMaxUnansweredWindow) {
              (*fetch)(std::min(window * 2, kMaxUnansweredWindow));
              return;
            }
            respondWithSearchResults(result, *answered, offset, limit, true,
                                     *callbackPtr);
          });
    } >> [callbackPtr](const drogon::orm::DrogonDbException& e) {
      Json::Value err;
      err["error"] = e.base().what();
      auto resp = HttpResponse::newHttpJsonResponse(err);
      resp->setStatusCode(k500InternalServerError);
      (*callbackPtr)(resp);
    };
  };

  (*fetch)(std::clamp(required, kMinUnansweredWindow, kMaxUnansweredWindow));
}

}  // namespace

void QuestionController::restSearchQuestions(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback) {
  Json::Value json;
  int offset, limit;
  bool unanswered_only;
  if (!parseSearchRequest(req, std::move(callback), json, offset, limit,
                          unanswered_only)) {
    return;
  }

  // The public endpoint has no user context, so unanswered_only cannot be
  // honoured; a client that sends it anyway gets the unfiltered result.
  // Age gating must be enforced server-side: when the client does not
  // provide an age, default to 0 so that only questions with min_age <= 0
  // (i.e. non-age-protected) are returned. An anonymous caller has no known
  // age, so the most restrictive reasonable assumption (a newborn) is
  // applied. A client that explicitly sends a higher age is trusted to do so
  // deliberately (e.g. a question admin or super admin or test harness); the
  // authenticated endpoint should be used for end-user browsing.
  if (!json.isMember("age")) {
    json["age"] = 0;
  }

  std::string sql;
  std::vector<std::string> params;
  buildSearchQuery(json, offset, limit, sql, params);
  executeSearchQuery(sql, params, std::move(callback), std::nullopt);
}

void QuestionController::restSearchQuestionsWithAuth(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback) {
  // 1. Authentication: the JWT filter stores the user id in the
  //    request attributes.
  std::string user_id = req->attributes()->get<std::string>("user_id");
  if (user_id.empty()) {
    Json::Value err;
    err["error"] = "Unauthenticated";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k401Unauthorized);
    callback(resp);
    return;
  }

  // 2. Parse and execute using shared helpers
  Json::Value json;
  int offset, limit;
  bool unanswered_only;
  if (!parseSearchRequest(req, std::move(callback), json, offset, limit,
                          unanswered_only)) {
    return;
  }

  // The answered-questions filter cannot be expressed in SQL (the stored hash
  // is an HMAC keyed with a server-side secret), so the unanswered-only path
  // paginates over the filtered result and therefore fetches its own window.
  if (unanswered_only) {
    executeUnansweredSearch(json, user_id, offset, limit, std::move(callback));
    return;
  }

  std::string sql;
  std::vector<std::string> params;
  buildSearchQuery(json, offset, limit, sql, params);
  executeSearchQuery(sql, params, std::move(callback), user_id);
}

void QuestionController::answerQuestion(
    const drogon::HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback, int questionId) {
  // 1. Authentication: the JWT filter stores the numeric user id in the
  //    request attributes. A missing/zero id means the request was not
  //    authenticated with a usable subject.
  std::string user_id = req->attributes()->get<std::string>("user_id");
  if (user_id.empty()) {
    Json::Value err;
    err["error"] = "Unauthenticated";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k401Unauthorized);
    callback(resp);
    return;
  }

  // 2. Request body must contain a numeric answer_id.
  auto jsonPtr = req->jsonObject();
  if (!jsonPtr) {
    Json::Value err;
    err["error"] = "No json object is found in the request";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return;
  }
  if (!jsonPtr->isMember("answer_id") ||
      !(*jsonPtr)["answer_id"].isIntegral()) {
    Json::Value err;
    err["error"] = "Field 'answer_id' (integer) is required";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return;
  }
  int64_t answer_id = (*jsonPtr)["answer_id"].asInt64();

  // Optional consent flag. It is only meaningful for questions flagged with a
  // special category (see below); for regular questions it is ignored
  // entirely.
  bool special_category_consent = false;
  if (jsonPtr->isMember("special_category_consent")) {
    if (!(*jsonPtr)["special_category_consent"].isBool()) {
      Json::Value err;
      err["error"] = "Field 'special_category_consent' must be a boolean";
      auto resp = HttpResponse::newHttpJsonResponse(err);
      resp->setStatusCode(k400BadRequest);
      callback(resp);
      return;
    }
    special_category_consent = (*jsonPtr)["special_category_consent"].asBool();
  }

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));
  auto qid = static_cast<int64_t>(questionId);

  // Opaque, non-reversible hash of the user id combined with the question id
  // (privacy-preserving): the database stores this instead of the raw id.
  // Including the question_id ensures the same user gets different hashes for
  // different questions, preventing cross-question correlation.
  std::string hash_user_id =
      vote_backend::utils::user_id_hasher().hash(user_id, qid);

  // Tags are NOT accepted from the request body. They are derived from the
  // authenticated user's profile in the users table: gender, nationality,
  // region and the birth year. The birth year is normalized into a
  // configurable age-bucket range (e.g. "25-29" for a 5-year bucket) so that
  // the raw birth year is never stored — only the anonymized range.
  dbClient->execSqlAsync(
      "SELECT birth_year, gender, nationality, region "
      "FROM users WHERE id = $1::uuid",
      [=](const Result& profile) {
        if (profile.empty()) {
          // The token was valid but the user no longer exists.
          Json::Value err;
          err["error"] = "Unauthenticated";
          auto resp = HttpResponse::newHttpJsonResponse(err);
          resp->setStatusCode(k401Unauthorized);
          (*callbackPtr)(resp);
          return;
        }

        // Build the tags from the user's profile.
        Json::Value tags_obj(Json::objectValue);
        if (!profile[0]["gender"].isNull()) {
          tags_obj["gender"] = profile[0]["gender"].as<std::string>();
        }
        if (!profile[0]["nationality"].isNull()) {
          tags_obj["nationality"] = profile[0]["nationality"].as<std::string>();
        }
        if (!profile[0]["region"].isNull()) {
          tags_obj["region"] = profile[0]["region"].as<std::string>();
        }
        if (!profile[0]["birth_year"].isNull()) {
          int birth_year = profile[0]["birth_year"].as<int>();
          auto bucket_cfg = load_age_bucket_config();
          std::string bucket = vote_backend::utils::bucketBirthYear(
              birth_year, bucket_cfg.bucket_size);
          if (!bucket.empty()) {
            tags_obj["age_bucket"] = bucket;
          }
        }
        Json::StreamWriterBuilder builder;
        builder["indentation"] = "";
        std::string tags_json = Json::writeString(builder, tags_obj);

        // Only *approved* questions can be answered. Pending/rejected
        // submissions must not be reachable for answering; 404 keeps their
        // existence hidden.
        *dbClient << "SELECT submission_status, special_category FROM "
                     "questions WHERE id = $1::bigint"
                  << qid >>
            [=](const Result& r) {
              if (r.empty() ||
                  r[0]["submission_status"].as<std::string>() != "approved") {
                Json::Value err;
                err["error"] = "Question not found";
                auto resp = HttpResponse::newHttpJsonResponse(err);
                resp->setStatusCode(k404NotFound);
                (*callbackPtr)(resp);
                return;
              }

              // Questions flagged with a special category (any value other
              // than 'none') may only be answered after explicit user
              // consent; for regular questions the consent parameter is
              // ignored entirely.
              const bool special_flagged =
                  specialCategoryFromString(
                      r[0]["special_category"].as<std::string>()) !=
                  SpecialCategoryType::none;
              if (special_flagged && !special_category_consent) {
                Json::Value err;
                err["error"] = "Consent is required to answer this question";
                auto resp = HttpResponse::newHttpJsonResponse(err);
                resp->setStatusCode(k400BadRequest);
                (*callbackPtr)(resp);
                return;
              }
              const bool record_consent = special_flagged;

              // Perform both inserts atomically so a failure leaves no
              // half-written state:
              //   - question_user insert enforces "one answer per user". We
              //     use ON CONFLICT DO NOTHING and inspect the affected row
              //     count: a count of 0 means the (question_id, hash_user_id)
              //     pair already exists, i.e. the user has already answered.
              //   - user_answers insert only happens if the answer option
              //     actually belongs to the question.
              dbClient->newTransactionAsync(
                  [=](const std::shared_ptr<drogon::orm::Transaction>& trans) {
                    if (!trans) {
                      Json::Value err;
                      err["error"] = "database timeout";
                      auto resp = HttpResponse::newHttpJsonResponse(err);
                      resp->setStatusCode(k500InternalServerError);
                      (*callbackPtr)(resp);
                      return;
                    }
                    auto cfg = load_hmac_config();
                    // When the question carries a special category the
                    // user's consent timestamp is recorded alongside the
                    // anonymous hash.
                    std::string qu_insert_sql =
                        "INSERT INTO question_user (question_id, "
                        "hash_user_id, key_version) "
                        "VALUES ($1::bigint, $2::text, $3::smallint) "
                        "ON CONFLICT (question_id, hash_user_id) DO NOTHING";
                    if (record_consent) {
                      qu_insert_sql =
                          "INSERT INTO question_user (question_id, "
                          "hash_user_id, key_version, consent_given_at) "
                          "VALUES ($1::bigint, $2::text, $3::smallint, "
                          "NOW()) "
                          "ON CONFLICT (question_id, hash_user_id) DO "
                          "NOTHING";
                    }
                    *trans << qu_insert_sql << qid << hash_user_id
                           << cfg.hmac_key_version >>
                        [=](const Result& r) {
                          if (r.affectedRows() == 0) {
                            // The user has already answered this question.
                            trans->rollback();
                            Json::Value err;
                            err["error"] =
                                "You have already answered this question";
                            auto resp = HttpResponse::newHttpJsonResponse(err);
                            resp->setStatusCode(k409Conflict);
                            (*callbackPtr)(resp);
                            return;
                          }
                          *trans << "INSERT INTO user_answers (question_id, "
                                    "answer_id, tags) "
                                    "SELECT $1::bigint, $2::bigint, "
                                    "COALESCE($3::jsonb, '{}'::jsonb) "
                                    "WHERE EXISTS (SELECT 1 FROM "
                                    "answer_options ao "
                                    "WHERE ao.id = $2::bigint AND "
                                    "ao.question_id = $1::bigint) "
                                    "RETURNING id"
                                 << qid << answer_id << tags_json >>
                              [=](const Result& r) {
                                if (r.size() == 0) {
                                  // The answer option does not belong to
                                  // this question.
                                  trans->rollback();
                                  Json::Value err;
                                  err["error"] =
                                      "answer_id does not belong to the "
                                      "given question";
                                  auto resp =
                                      HttpResponse::newHttpJsonResponse(err);
                                  resp->setStatusCode(k400BadRequest);
                                  (*callbackPtr)(resp);
                                  return;
                                }
                                Json::Value ret;
                                ret["id"] = static_cast<Json::Int64>(
                                    r[0]["id"].as<long long>());
                                ret["question_id"] =
                                    static_cast<Json::Int64>(qid);
                                ret["answer_id"] =
                                    static_cast<Json::Int64>(answer_id);
                                auto resp =
                                    HttpResponse::newHttpJsonResponse(ret);
                                resp->setStatusCode(k201Created);
                                trans->setCommitCallback(
                                    [=](bool) { (*callbackPtr)(resp); });
                              } >>
                              [=](const DrogonDbException& e) {
                                trans->rollback();
                                LOG_ERROR << fmt::format(
                                    "answerQuestion user_answers insert "
                                    "failed: {}",
                                    e.base().what());
                                Json::Value err;
                                err["error"] = "database error";
                                auto resp =
                                    HttpResponse::newHttpJsonResponse(err);
                                resp->setStatusCode(k500InternalServerError);
                                (*callbackPtr)(resp);
                              };
                        } >>
                        [=](const DrogonDbException& e) {
                          trans->rollback();
                          LOG_ERROR << fmt::format(
                              "answerQuestion question_user insert failed: "
                              "{}",
                              e.base().what());
                          Json::Value err;
                          err["error"] = "database error";
                          auto resp = HttpResponse::newHttpJsonResponse(err);
                          resp->setStatusCode(k500InternalServerError);
                          (*callbackPtr)(resp);
                        };
                  });  // end newTransactionAsync
            }  // end status-check success lambda
            >> [=](const DrogonDbException& e) {
                LOG_ERROR << fmt::format(
                    "answerQuestion status check failed: {}", e.base().what());
                Json::Value err;
                err["error"] = "database error";
                auto resp = HttpResponse::newHttpJsonResponse(err);
                resp->setStatusCode(k500InternalServerError);
                (*callbackPtr)(resp);
              };
      },  // end profile-fetch success callback
      [=](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("answerQuestion profile fetch failed: {}",
                                 e.base().what());
        Json::Value err;
        err["error"] = "database error";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k500InternalServerError);
        (*callbackPtr)(resp);
      },
      user_id);
}

// DELETE /questions/{1}/answer: delete the authenticated user's answer to
// a question. Removes the row from user_answers and the tracking row from
// question_user.
void QuestionController::deleteAnswer(
    const drogon::HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback, int questionId) {
  // 1. Authentication: the JWT filter stores the user id in the request
  //    attributes.
  std::string user_id = req->attributes()->get<std::string>("user_id");
  if (user_id.empty()) {
    Json::Value err;
    err["error"] = "Unauthenticated";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k401Unauthorized);
    callback(resp);
    return;
  }

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));
  auto qid = static_cast<int64_t>(questionId);

  // Opaque, non-reversible hash of the user id combined with the question id
  // (same hashing as used in answerQuestion).
  std::string hash_user_id =
      vote_backend::utils::user_id_hasher().hash(user_id, qid);

  // Check that the question exists and is approved (answers can only be
  // given to approved questions; this keeps the semantics consistent).
  *dbClient << "SELECT id, submission_status FROM questions "
               "WHERE id = $1::bigint"
            << qid >>
      [=](const Result& r) {
        if (r.empty() ||
            r[0]["submission_status"].as<std::string>() != "approved") {
          Json::Value err;
          err["error"] = "Question not found";
          auto resp = HttpResponse::newHttpJsonResponse(err);
          resp->setStatusCode(k404NotFound);
          (*callbackPtr)(resp);
          return;
        }

        // Delete both rows atomically in a transaction.
        dbClient->newTransactionAsync(
            [=](const std::shared_ptr<drogon::orm::Transaction>& trans) {
              if (!trans) {
                Json::Value err;
                err["error"] = "database timeout";
                auto resp = HttpResponse::newHttpJsonResponse(err);
                resp->setStatusCode(k500InternalServerError);
                (*callbackPtr)(resp);
                return;
              }

              // Delete from user_answers first.
              *trans << "DELETE FROM user_answers "
                        "WHERE question_id = $1::bigint AND "
                        "EXISTS (SELECT 1 FROM answer_options ao "
                        "WHERE ao.id = user_answers.answer_id AND "
                        "ao.question_id = $1::bigint)"
                     << qid >>
                  [=](const Result&) {
                    // Delete from question_user (the tracking row).
                    *trans << "DELETE FROM question_user "
                              "WHERE question_id = $1::bigint AND "
                              "hash_user_id = $2::text"
                           << qid << hash_user_id >>
                        [=](const Result& r2) {
                          if (r2.affectedRows() == 0) {
                            // No tracking row found - user hadn't answered.
                            trans->rollback();
                            Json::Value err;
                            err["error"] = "No answer found for this question";
                            auto resp = HttpResponse::newHttpJsonResponse(err);
                            resp->setStatusCode(k404NotFound);
                            (*callbackPtr)(resp);
                            return;
                          }

                          Json::Value ret;
                          ret["message"] = "Answer deleted";
                          auto resp = HttpResponse::newHttpJsonResponse(ret);
                          resp->setStatusCode(k200OK);
                          trans->setCommitCallback(
                              [=](bool) { (*callbackPtr)(resp); });
                        } >>
                        [=](const DrogonDbException& e) {
                          trans->rollback();
                          LOG_ERROR << fmt::format(
                              "deleteAnswer question_user delete failed: {}",
                              e.base().what());
                          Json::Value err;
                          err["error"] = "database error";
                          auto resp = HttpResponse::newHttpJsonResponse(err);
                          resp->setStatusCode(k500InternalServerError);
                          (*callbackPtr)(resp);
                        };
                  } >>
                  [=](const DrogonDbException& e) {
                    trans->rollback();
                    LOG_ERROR << fmt::format(
                        "deleteAnswer user_answers delete failed: {}",
                        e.base().what());
                    Json::Value err;
                    err["error"] = "database error";
                    auto resp = HttpResponse::newHttpJsonResponse(err);
                    resp->setStatusCode(k500InternalServerError);
                    (*callbackPtr)(resp);
                  };
            });
      } >>
      [=](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("deleteAnswer question check failed: {}",
                                 e.base().what());
        Json::Value err;
        err["error"] = "database error";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k500InternalServerError);
        (*callbackPtr)(resp);
      };
}

namespace {
// Serialize a questions row (including the submission-workflow columns) to
// JSON for the "my submissions" and admin review-queue endpoints.
Json::Value submissionToJson(const drogon::orm::Row& row) {
  Json::Value q;
  q["id"] = Json::Value(static_cast<Json::Int64>(row["id"].as<long long>()));
  q["text"] = row["text"].as<std::string>();
  // A submission the user filed without a category reports null here; an
  // administrator has to assign one before the question may be approved.
  q["category_id"] = categoryIdToJson(row["category_id"]);
  q["language"] = row["language"].as<std::string>();
  q["min_age"] =
      Json::Value(static_cast<Json::Int64>(row["min_age"].as<long long>()));
  q["created_at"] = row["created_at"].as<std::string>();
  q["special_category"] = row["special_category"].as<std::string>();
  if (!row["submission_status"].isNull()) {
    q["submission_status"] = row["submission_status"].as<std::string>();
  }
  if (!row["submitted_by"].isNull()) {
    q["submitted_by"] = row["submitted_by"].as<std::string>();
  }
  if (!row["reviewed_by"].isNull()) {
    q["reviewed_by"] = row["reviewed_by"].as<std::string>();
  }
  return q;
}

// Serializes an answer_submissions row (joined with its question) to JSON. The
// `question_text` and `language` columns come from the joined questions row, so
// the review screens can render the question next to the proposed option
// without an extra request per row.
Json::Value answerSubmissionToJson(const drogon::orm::Row& row) {
  Json::Value s;
  s["id"] = Json::Value(static_cast<Json::Int64>(row["id"].as<long long>()));
  s["question_id"] =
      Json::Value(static_cast<Json::Int64>(row["question_id"].as<long long>()));
  s["question_text"] = row["question_text"].as<std::string>();
  s["text"] = row["text"].as<std::string>();
  s["language"] = row["language"].as<std::string>();
  if (!row["submission_status"].isNull()) {
    s["submission_status"] = row["submission_status"].as<std::string>();
  }
  s["created_at"] = row["created_at"].as<std::string>();
  if (!row["submitted_by"].isNull()) {
    s["submitted_by"] = row["submitted_by"].as<std::string>();
  }
  if (!row["reviewed_by"].isNull()) {
    s["reviewed_by"] = row["reviewed_by"].as<std::string>();
  }
  if (!row["reviewed_at"].isNull()) {
    s["reviewed_at"] = row["reviewed_at"].as<std::string>();
  }
  return s;
}

// Columns shared by every query that returns answer submissions, with the
// question's text and language joined in (`s` = answer_submissions,
// `q` = questions).
constexpr const char* kAnswerSubmissionColumns =
    "s.id, s.question_id, q.text AS question_text, s.text, q.language, "
    "s.submission_status, s.created_at, s.submitted_by, s.reviewed_by, "
    "s.reviewed_at";
}  // namespace

void QuestionController::getMySubmissions(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback) {
  std::string user_id = req->attributes()->get<std::string>("user_id");
  if (user_id.empty()) {
    Json::Value err;
    err["error"] = "Unauthenticated";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k401Unauthorized);
    callback(resp);
    return;
  }

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  *dbClient << "SELECT id, text, category_id, language, min_age, created_at, "
               "special_category, submission_status, submitted_by, "
               "reviewed_by "
               "FROM questions "
               "WHERE submitted_by = $1::uuid "
               "ORDER BY created_at DESC"
            << user_id >>
      [callbackPtr](const Result& r) {
        Json::Value arr(Json::arrayValue);
        for (const auto& row : r) {
          arr.append(submissionToJson(row));
        }
        (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
      } >>
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("getMySubmissions DB error: {}",
                                 e.base().what());
        Json::Value err;
        err["error"] = "database error";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k500InternalServerError);
        (*callbackPtr)(resp);
      };
}

void QuestionController::listSubmissions(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  auto handle = [callbackPtr](const Result& r) {
    Json::Value arr(Json::arrayValue);
    for (const auto& row : r) {
      arr.append(submissionToJson(row));
    }
    (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
  };
  auto onError = [callbackPtr](const DrogonDbException& e) {
    LOG_ERROR << fmt::format("listSubmissions DB error: {}", e.base().what());
    Json::Value err;
    err["error"] = "database error";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k500InternalServerError);
    (*callbackPtr)(resp);
  };

  // Optional ?status=pending|rejected filter; otherwise the full review queue
  // (everything that is not yet approved) is returned.
  std::string status = req->getParameter("status");
  if (!status.empty() && (status == "pending" || status == "rejected")) {
    *dbClient << "SELECT id, text, category_id, language, min_age, created_at, "
                 "special_category, submission_status, submitted_by, "
                 "reviewed_by "
                 "FROM questions "
                 "WHERE submission_status = $1::text "
                 "ORDER BY created_at DESC"
              << status >>
        handle >> onError;
  } else {
    *dbClient << "SELECT id, text, category_id, language, min_age, created_at, "
                 "special_category, submission_status, submitted_by, "
                 "reviewed_by "
                 "FROM questions "
                 "WHERE submission_status <> 'approved' "
                 "ORDER BY created_at DESC" >>
        handle >> onError;
  }
}

void QuestionController::approveQuestion(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback,
    int questionId) {
  // Reviewed-by is taken from the verified admin JWT; clients cannot forge it.
  std::string admin_id = req->attributes()->get<std::string>("user_id");

  // Optional body: {"min_age"?: integer, "special_category"?: string,
  // "category_id"?: integer, "answer_options"?: string[]}. The submitting user
  // no longer chooses a minimum age; the approving admin sets it here (default
  // 0, i.e. no age restriction) along with the GDPR special category flag
  // (default 'none').
  //
  // "category_id" and "answer_options" complete what the submitter was allowed
  // to leave out: an approved question always needs a category and at least one
  // answer option. Answer options are only accepted for a question that has
  // none yet — the options a user submitted are never replaced.
  int64_t min_age = 0;
  std::string special_category = "none";
  std::optional<int64_t> body_category_id;
  std::vector<std::string> answer_options;
  if (auto jsonPtr = req->getJsonObject()) {
    if (jsonPtr->isMember("min_age")) {
      if (!(*jsonPtr)["min_age"].isIntegral()) {
        Json::Value err;
        err["error"] = "Field 'min_age' must be an integer";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
      }
      const Json::Int64 requested = (*jsonPtr)["min_age"].asInt64();
      constexpr Json::Int64 kMaxMinAge = 120;
      if (requested < 0 || requested > kMaxMinAge) {
        Json::Value err;
        err["error"] =
            fmt::format("Field 'min_age' must be between 0 and {}", kMaxMinAge);
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
      }
      min_age = requested;
    }
    if (jsonPtr->isMember("special_category")) {
      if (!(*jsonPtr)["special_category"].isString()) {
        Json::Value err;
        err["error"] = "Field 'special_category' must be a string";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
      }
      const std::string label = (*jsonPtr)["special_category"].asString();
      // A label is valid when it round-trips through the enum unchanged.
      if (specialCategoryToString(specialCategoryFromString(label)) != label) {
        Json::Value err;
        err["error"] = "Unknown value for field 'special_category'";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
      }
      special_category = label;
    }
    if (jsonPtr->isMember("category_id") &&
        !(*jsonPtr)["category_id"].isNull()) {
      if (!(*jsonPtr)["category_id"].isIntegral()) {
        Json::Value err;
        err["error"] = "Field 'category_id' must be an integer";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
      }
      body_category_id = (*jsonPtr)["category_id"].asInt64();
    }
    if (jsonPtr->isMember("answer_options") &&
        !(*jsonPtr)["answer_options"].isNull()) {
      auto normalized = normalizeAnswerOptions((*jsonPtr)["answer_options"]);
      if (!normalized.ok) {
        Json::Value err;
        err["error"] = normalized.error;
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k400BadRequest);
        callback(resp);
        return;
      }
      answer_options = std::move(normalized.texts);
    }
  }

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));
  const int64_t qid = static_cast<int64_t>(questionId);

  // Answers the request with a JSON {"error": message} body and the given
  // status, which is what every rejection below reports.
  auto respondWithError = [callbackPtr](const std::string& message,
                                        drogon::HttpStatusCode status) {
    Json::Value err;
    err["error"] = message;
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(status);
    (*callbackPtr)(resp);
  };
  auto respondWithDatabaseError = [callbackPtr](const std::string& context,
                                                const DrogonDbException& e) {
    LOG_ERROR << fmt::format("QuestionController::approveQuestion {}: {}",
                             context, e.base().what());
    Json::Value err;
    err["error"] = "database error";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k500InternalServerError);
    (*callbackPtr)(resp);
  };

  // Body of a successful approval: the updated submission plus the answer
  // options the question carries, so a client can refresh from this one call.
  auto approvalBody = [](const drogon::orm::Row& row, int64_t question_id,
                         const Result& options) {
    Json::Value body = submissionToJson(row);
    body["answer_options"] = answerOptionsToJson(options, question_id);
    return body;
  };

  // Load the submission. Everything that follows completes what the submitter
  // may have left out, so the status, the stored category and the stored answer
  // options are all resolved before anything is written.
  //
  // Validation order (DESIGN-question-submission.md): the submission has to be
  // pending, the question needs a category, and it needs answer options.
  *dbClient << "SELECT id, category_id, language, submission_status "
               "FROM questions WHERE id = $1::bigint"
            << qid >>
      [=](const Result& submission) {
        // 1. Only a pending submission may be reviewed.
        if (submission.empty()) {
          auto resp = HttpResponse::newHttpResponse();
          resp->setStatusCode(k404NotFound);
          (*callbackPtr)(resp);
          return;
        }
        if (submission[0]["submission_status"].as<std::string>() != "pending") {
          respondWithError("the question has already been reviewed",
                           k409Conflict);
          return;
        }
        const std::string language =
            submission[0]["language"].as<std::string>();

        // 2. The category the question goes public with: the one chosen during
        //    this approval, or the one the submitter filed it under.
        const auto& stored_category = submission[0]["category_id"];
        std::optional<int64_t> category = body_category_id;
        if (!category && !stored_category.isNull()) {
          category = stored_category.as<long long>();
        }
        if (!category) {
          respondWithError("a category is required to approve a question",
                           k400BadRequest);
          return;
        }

        // 3. The category has to exist in the language the question is asked
        //    in; the public search joins the category name on the language, so
        //    a category from another language would make the approved question
        //    unlistable. Asking for a different category fixes it, so the
        //    message says what to change.
        *dbClient << "SELECT id FROM categories "
                     "WHERE id = $1::bigint AND language = $2::char(2)"
                  << *category << language >>
            [=](const Result& found) {
              if (found.empty()) {
                if (body_category_id) {
                  respondWithError(
                      fmt::format(
                          "Field 'category_id' does not reference an existing "
                          "category of language '{}'",
                          language),
                      k400BadRequest);
                  return;
                }
                respondWithError(
                    fmt::format(
                        "the category of this submission is not available in "
                        "language '{}'; approve it with a valid 'category_id'",
                        language),
                    k400BadRequest);
                return;
              }

              // 4. / 5. The answer options of the question. Ones the submitter
              //    provided are kept as they are; missing ones are appended
              //    here, so a question that arrived with a single option can
              //    still be completed rather than having to be resubmitted.
              //
              //    Two options is the minimum for a meaningful vote: an
              //    approved question is public and, because answers cannot be
              //    edited afterwards, a one-option question could never be
              //    repaired. Nothing is ever updated or removed, so the
              //    submitter's own options stay untouched.
              *dbClient << "SELECT id, text FROM answer_options "
                           "WHERE question_id = $1::bigint ORDER BY id"
                        << qid >>
                  [=](const Result& existing) {
                    constexpr size_t kMinAnswerOptions = 2;
                    if (existing.size() >= kMinAnswerOptions &&
                        !answer_options.empty()) {
                      respondWithError(
                          "the question already has answer options",
                          k409Conflict);
                      return;
                    }
                    if (existing.size() + answer_options.size() <
                        kMinAnswerOptions) {
                      respondWithError(
                          "at least two answer options are required to "
                          "approve a question",
                          k400BadRequest);
                      return;
                    }

                    // 6. Category, answer options and status change are written
                    //    in one transaction, so an approval either produces a
                    //    complete public question or leaves the submission
                    //    untouched.
                    dbClient->newTransactionAsync(
                        [=](const std::shared_ptr<drogon::orm::Transaction>&
                                trans) {
                          if (!trans) {
                            Json::Value err;
                            err["error"] = "database timeout";
                            auto resp = HttpResponse::newHttpJsonResponse(err);
                            resp->setStatusCode(k500InternalServerError);
                            (*callbackPtr)(resp);
                            return;
                          }

                          // Responds only once the transaction has committed,
                          // so a client never sees a success that was rolled
                          // back afterwards.
                          auto respondAfterCommit =
                              [callbackPtr, trans](const Json::Value& body) {
                                auto resp =
                                    HttpResponse::newHttpJsonResponse(body);
                                trans->setCommitCallback(
                                    [=](bool) { (*callbackPtr)(resp); });
                              };

                          *trans << "UPDATE questions "
                                    "SET submission_status = 'approved', "
                                    "    reviewed_by = $2::uuid, "
                                    "    reviewed_at = NOW(), "
                                    "    min_age = $3::bigint, "
                                    "    special_category = "
                                    "$4::special_category_type, "
                                    "    category_id = $5::bigint "
                                    "WHERE id = $1::bigint AND "
                                    "submission_status = 'pending' "
                                    "RETURNING id, text, category_id, "
                                    "language, min_age, created_at, "
                                    "special_category, submission_status, "
                                    "submitted_by, reviewed_by"
                                 << qid << admin_id << min_age
                                 << special_category << *category >>
                              [=](const Result& updated) {
                                // The pending guard above makes a concurrent
                                // review of the same submission a no-op.
                                if (updated.empty()) {
                                  trans->rollback();
                                  respondWithError(
                                      "the question has already been reviewed",
                                      k409Conflict);
                                  return;
                                }
                                if (answer_options.empty()) {
                                  // Nothing to insert: report the options the
                                  // question carries.
                                  respondAfterCommit(
                                      approvalBody(updated[0], qid, existing));
                                  return;
                                }

                                // Build a single multi-row INSERT for the
                                // options supplied with the approval. Every
                                // text is bound as its own parameter (no
                                // string interpolation) so the statement is
                                // injection-safe and the order is preserved
                                // ($1 is the question id).
                                std::string optSql =
                                    "INSERT INTO answer_options "
                                    "(question_id, text) VALUES ";
                                for (size_t i = 0; i < answer_options.size();
                                     ++i) {
                                  if (i) optSql += ", ";
                                  optSql += fmt::format(
                                      "($1::bigint, ${}::text)", i + 2);
                                }
                                optSql += " RETURNING id, text";

                                auto binder = *trans << optSql;
                                binder << qid;
                                for (const auto& t : answer_options) {
                                  binder << t;
                                }
                                binder >> [=](const Result& inserted) {
                                  // The question's options are the ones the
                                  // submitter provided, in their order, plus
                                  // the ones appended here.
                                  Json::Value body =
                                      approvalBody(updated[0], qid, existing);
                                  appendAnswerOptions(body["answer_options"],
                                                      inserted, qid);
                                  respondAfterCommit(body);
                                } >> [=](const DrogonDbException& e) {
                                  trans->rollback();
                                  respondWithDatabaseError(
                                      "answer_options insert failed", e);
                                };
                              }  // end UPDATE success lambda
                              >> [=](const DrogonDbException& e) {
                                  trans->rollback();
                                  respondWithDatabaseError("update failed", e);
                                };  // end UPDATE error lambda
                        });  // end newTransactionAsync
                  }  // end answer options lookup
                  >> [=](const DrogonDbException& e) {
                      respondWithDatabaseError("answer options lookup", e);
                    };
            }  // end category lookup success lambda
            >> [=](const DrogonDbException& e) {
                respondWithDatabaseError("category lookup", e);
              };
      }  // end submission lookup success lambda
      >> [=](const DrogonDbException& e) {
          respondWithDatabaseError("submission lookup", e);
        };
}

void QuestionController::rejectQuestion(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback,
    int questionId) {
  std::string admin_id = req->attributes()->get<std::string>("user_id");

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  *dbClient << "UPDATE questions "
               "SET submission_status = 'rejected', "
               "    reviewed_by = $2::uuid, "
               "    reviewed_at = NOW() "
               "WHERE id = $1::bigint "
               "RETURNING id, text, category_id, language, min_age, "
               "created_at, special_category, submission_status, "
               "submitted_by, reviewed_by"
            << static_cast<int64_t>(questionId) << admin_id >>
      [callbackPtr](const Result& r) {
        if (r.empty()) {
          auto resp = HttpResponse::newHttpResponse();
          resp->setStatusCode(k404NotFound);
          (*callbackPtr)(resp);
          return;
        }
        (*callbackPtr)(
            HttpResponse::newHttpJsonResponse(submissionToJson(r[0])));
      } >>
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("rejectQuestion DB error: {}",
                                 e.base().what());
        Json::Value err;
        err["error"] = "database error";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k500InternalServerError);
        (*callbackPtr)(resp);
      };
}

void QuestionController::getAdminAnswerOptions(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback,
    int questionId) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  // Administrators review submissions of every status, so the answer options of
  // any question are returned here without the approved/owner visibility check
  // applied to the public endpoint. The question must still exist.
  *dbClient << "SELECT id FROM questions WHERE id = $1::bigint"
            << static_cast<int64_t>(questionId) >>
      [dbClient, callbackPtr](const Result& r) {
        if (r.empty()) {
          auto resp = HttpResponse::newHttpResponse();
          resp->setStatusCode(k404NotFound);
          (*callbackPtr)(resp);
          return;
        }
        *dbClient << "SELECT id, question_id, text FROM answer_options "
                     "WHERE question_id = $1::bigint ORDER BY id"
                  << static_cast<int64_t>(r[0]["id"].as<long long>()) >>
            [callbackPtr](const Result& opts) {
              Json::Value arr(Json::arrayValue);
              for (const auto& row : opts) {
                Json::Value o;
                o["id"] = Json::Value(
                    static_cast<Json::Int64>(row["id"].as<long long>()));
                o["question_id"] = Json::Value(static_cast<Json::Int64>(
                    row["question_id"].as<long long>()));
                o["text"] = row["text"].as<std::string>();
                arr.append(o);
              }
              (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
            } >>
            [callbackPtr](const DrogonDbException& e) {
              LOG_ERROR << fmt::format("getAdminAnswerOptions DB error: {}",
                                       e.base().what());
              Json::Value err;
              err["error"] = "database error";
              auto resp = HttpResponse::newHttpJsonResponse(err);
              resp->setStatusCode(k500InternalServerError);
              (*callbackPtr)(resp);
            };
      } >>
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("getAdminAnswerOptions DB error: {}",
                                 e.base().what());
        Json::Value err;
        err["error"] = "database error";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k500InternalServerError);
        (*callbackPtr)(resp);
      };
}

void QuestionController::deleteQuestion(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback,
    int questionId) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  // Delete the question. Dependent rows in answer_options, user_answers and
  // question_user are removed automatically via ON DELETE CASCADE foreign-key
  // rules defined in migrations/000001_init.up.sql. A single DELETE ...
  // RETURNING statement is sufficient: if no row is returned the question did
  // not exist.
  *dbClient << "DELETE FROM questions WHERE id = $1::bigint "
               "RETURNING id, text, submission_status"
            << static_cast<int64_t>(questionId) >>
      [callbackPtr](const Result& r) {
        if (r.empty()) {
          Json::Value err;
          err["error"] = "Question not found";
          auto resp = HttpResponse::newHttpJsonResponse(err);
          resp->setStatusCode(k404NotFound);
          (*callbackPtr)(resp);
          return;
        }
        Json::Value ret;
        ret["id"] =
            Json::Value(static_cast<Json::Int64>(r[0]["id"].as<long long>()));
        if (!r[0]["text"].isNull()) {
          ret["text"] = r[0]["text"].as<std::string>();
        }
        if (!r[0]["submission_status"].isNull()) {
          ret["submission_status"] =
              r[0]["submission_status"].as<std::string>();
        }
        ret["message"] = "Question deleted";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k200OK);
        (*callbackPtr)(resp);
      } >>
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("deleteQuestion DB error: {}",
                                 e.base().what());
        Json::Value err;
        err["error"] = "database error";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k500InternalServerError);
        (*callbackPtr)(resp);
      };
}

void QuestionController::changeQuestionText(
    const drogon::HttpRequestPtr& req,
    std::function<void(const drogon::HttpResponsePtr&)>&& callback,
    int questionId) {
  // 1. The request body must be a JSON object with a non-empty "text" field.
  auto jsonPtr = req->jsonObject();
  if (!jsonPtr) {
    Json::Value err;
    err["error"] = "No json object is found in the request";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return;
  }
  if (!jsonPtr->isMember("text") || !(*jsonPtr)["text"].isString() ||
      (*jsonPtr)["text"].asString().empty()) {
    Json::Value err;
    err["error"] = "Field 'text' (string, non-empty) is required";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return;
  }
  const std::string newText = (*jsonPtr)["text"].asString();

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  // Update only the text column and return the updated row so the caller can
  // verify the change. If no row is returned the question did not exist.
  *dbClient << "UPDATE questions SET text = $1::text "
               "WHERE id = $2::bigint "
               "RETURNING id, text, submission_status"
            << newText << static_cast<int64_t>(questionId) >>
      [callbackPtr](const Result& r) {
        if (r.empty()) {
          Json::Value err;
          err["error"] = "Question not found";
          auto resp = HttpResponse::newHttpJsonResponse(err);
          resp->setStatusCode(k404NotFound);
          (*callbackPtr)(resp);
          return;
        }
        Json::Value ret;
        ret["id"] =
            Json::Value(static_cast<Json::Int64>(r[0]["id"].as<long long>()));
        ret["text"] = r[0]["text"].as<std::string>();
        if (!r[0]["submission_status"].isNull()) {
          ret["submission_status"] =
              r[0]["submission_status"].as<std::string>();
        }
        ret["message"] = "Question text updated";
        auto resp = HttpResponse::newHttpJsonResponse(ret);
        resp->setStatusCode(k200OK);
        (*callbackPtr)(resp);
      } >>
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("changeQuestionText DB error: {}",
                                 e.base().what());
        Json::Value err;
        err["error"] = "database error";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k500InternalServerError);
        (*callbackPtr)(resp);
      };
}

void QuestionController::getOne(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback, int questionId) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  // Public endpoint: only approved questions are visible.
  *dbClient << "SELECT id, text, category_id, language, min_age, created_at, "
               "special_category, submission_status, submitted_by "
               "FROM questions "
               "WHERE id = $1::bigint AND submission_status = 'approved'"
            << static_cast<int64_t>(questionId) >>
      [callbackPtr](const Result& r) {
        if (r.empty()) {
          auto resp = HttpResponse::newHttpResponse();
          resp->setStatusCode(k404NotFound);
          (*callbackPtr)(resp);
          return;
        }
        (*callbackPtr)(HttpResponse::newHttpJsonResponse(questionToJson(r[0])));
      } >>
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format("QuestionController::getOne DB error: {}",
                                 e.base().what());
        Json::Value err;
        err["error"] = "database error";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k500InternalServerError);
        (*callbackPtr)(resp);
      };
}

void QuestionController::get(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  // Public endpoint: only approved questions are visible.
  std::string sql =
      "SELECT id, text, category_id, language, min_age, created_at, "
      "special_category, submission_status, submitted_by "
      "FROM questions "
      "WHERE submission_status = 'approved'";

  // ORDER BY (whitelisted columns only).
  std::string orderBy = " ORDER BY created_at DESC";
  auto& parameters = req->parameters();
  auto it = parameters.find("sort");
  if (it != parameters.end() && !it->second.empty()) {
    auto fields = drogon::utils::splitString(it->second, ",");
    std::string ob;
    for (auto& field : fields) {
      if (field.empty()) continue;
      std::string dir = "ASC";
      std::string col = field;
      if (col[0] == '+') {
        col = col.substr(1);
      } else if (col[0] == '-') {
        col = col.substr(1);
        dir = "DESC";
      }
      if (kSortableColumns.count(col)) {
        if (!ob.empty()) ob += ", ";
        ob += col + " " + dir;
      }
    }
    if (!ob.empty()) orderBy = " ORDER BY " + ob;
  }
  sql += orderBy;

  // LIMIT / OFFSET (integers parsed from query parameters, safe to inline).
  long long limit = -1;
  long long offset = 0;
  it = parameters.find("limit");
  if (it != parameters.end()) {
    try {
      limit = std::stoll(it->second);
    } catch (...) {
    }
  }
  it = parameters.find("offset");
  if (it != parameters.end()) {
    try {
      offset = std::stoll(it->second);
    } catch (...) {
    }
  }
  if (offset > 0) sql += " OFFSET " + std::to_string(offset);
  if (limit > 0) sql += " LIMIT " + std::to_string(limit);

  *dbClient << sql >> [callbackPtr](const Result& r) {
    Json::Value arr(Json::arrayValue);
    for (const auto& row : r) {
      arr.append(questionToJson(row));
    }
    (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
  } >> [callbackPtr](const DrogonDbException& e) {
    LOG_ERROR << fmt::format("QuestionController::get DB error: {}",
                             e.base().what());
    Json::Value err;
    err["error"] = "database error";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k500InternalServerError);
    (*callbackPtr)(resp);
  };
}

void QuestionController::submitQuestion(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback) {
  auto jsonPtr = req->jsonObject();
  if (!jsonPtr) {
    Json::Value err;
    err["error"] = "No json object is found in the request";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return;
  }

  // --- Validation (mirrors the generated model rules) -----------------------
  if (!(*jsonPtr).isMember("text") || !(*jsonPtr)["text"].isString() ||
      (*jsonPtr)["text"].asString().empty()) {
    Json::Value err;
    err["error"] = "Field 'text' (string, non-empty) is required";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return;
  }
  // --- Category (optional) --------------------------------------------------
  // Only the question text is mandatory. A submission may be filed without a
  // category; a question admin or super admin assigns one while approving it.
  // When a category is given it has to exist and be defined in the question's
  // language, so the approved question can be listed with a category name.
  std::optional<int64_t> categoryId;
  if ((*jsonPtr).isMember("category_id") &&
      !(*jsonPtr)["category_id"].isNull()) {
    if (!(*jsonPtr)["category_id"].isIntegral()) {
      Json::Value err;
      err["error"] = "Field 'category_id' must be an integer";
      auto resp = HttpResponse::newHttpJsonResponse(err);
      resp->setStatusCode(k400BadRequest);
      callback(resp);
      return;
    }
    categoryId = (*jsonPtr)["category_id"].asInt64();
  }
  if (!(*jsonPtr).isMember("language") || !(*jsonPtr)["language"].isString() ||
      (*jsonPtr)["language"].asString().size() != 2) {
    Json::Value err;
    err["error"] = "Field 'language' (2-char code) is required";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return;
  }

  // The minimum age is no longer chosen by the submitting user; admins set
  // it (together with the special category) when approving the question.
  if ((*jsonPtr).isMember("min_age")) {
    Json::Value err;
    err["error"] =
        "Field 'min_age' is not accepted; it is set when the question is "
        "approved";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return;
  }

  // --- Answer options (optional) --------------------------------------------
  // Each option is either a plain string or an object carrying a non-empty
  // "text". They are normalized to a list of texts and persisted in the
  // answer_options table pointing at the newly created question. The list may
  // be empty: a question may be filed without options, which a question admin
  // or super admin completes during approval.
  std::vector<std::string> optionTexts;
  if ((*jsonPtr).isMember("answer_options") &&
      !(*jsonPtr)["answer_options"].isNull()) {
    auto answerOptions = normalizeAnswerOptions((*jsonPtr)["answer_options"]);
    if (!answerOptions.ok) {
      Json::Value err;
      err["error"] = answerOptions.error;
      auto resp = HttpResponse::newHttpJsonResponse(err);
      resp->setStatusCode(k400BadRequest);
      callback(resp);
      return;
    }
    optionTexts = std::move(answerOptions.texts);
  }

  // The submitter is taken from the verified JWT, never from the request body,
  // so a user cannot forge ownership or self-approve.
  std::string user_id = req->attributes()->get<std::string>("user_id");
  if (user_id.empty()) {
    Json::Value err;
    err["error"] = "Unauthenticated";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k401Unauthorized);
    callback(resp);
    return;
  }

  const std::string text = (*jsonPtr)["text"].asString();
  const std::string language = (*jsonPtr)["language"].asString();

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  // Insert the question AND its answer options inside a single transaction so
  // the submission is atomic: if any insert fails the whole submission is
  // rolled back and no partial record is left behind.
  auto insertSubmission = [=](const std::optional<int64_t>& category) {
    dbClient->newTransactionAsync(
        [=](const std::shared_ptr<drogon::orm::Transaction>& trans) {
          if (!trans) {
            Json::Value err;
            err["error"] = "database timeout";
            auto resp = HttpResponse::newHttpJsonResponse(err);
            resp->setStatusCode(k500InternalServerError);
            (*callbackPtr)(resp);
            return;
          }

          *trans << "INSERT INTO questions (text, category_id, language, "
                    "submission_status, submitted_by) "
                    "VALUES ($1::text, $2::bigint, $3::char(2), 'pending', "
                    "$4::uuid) "
                    "RETURNING id, text, category_id, language, min_age, "
                    "created_at, special_category, submission_status, "
                    "submitted_by"
                 << text << category << language << user_id >>
              [=](const Result& r) {
                const int64_t new_qid = r[0]["id"].as<long long>();

                // A submission without answer options is complete on its own:
                // commit the question insert and report an empty list.
                if (optionTexts.empty()) {
                  Json::Value out = questionToJson(r[0]);
                  out["answer_options"] = Json::Value(Json::arrayValue);
                  auto resp = HttpResponse::newHttpJsonResponse(out);
                  resp->setStatusCode(k201Created);
                  trans->setCommitCallback([=](bool) { (*callbackPtr)(resp); });
                  return;
                }

                // Build a single multi-row INSERT for all answer options.
                // Every text is bound as its own parameter (no string
                // interpolation) so the statement is injection-safe and the
                // option order is preserved (placeholder $1 is the question
                // id).
                std::string optSql =
                    "INSERT INTO answer_options (question_id, text) VALUES ";
                for (size_t i = 0; i < optionTexts.size(); ++i) {
                  if (i) optSql += ", ";
                  optSql += fmt::format("($1::bigint, ${}::text)", i + 2);
                }
                optSql += " RETURNING id, text";

                auto binder = *trans << optSql;
                binder << new_qid;
                for (const auto& t : optionTexts) binder << t;
                binder >> [=](const Result& opts) {
                  Json::Value out = questionToJson(r[0]);
                  out["answer_options"] = answerOptionsToJson(opts, new_qid);
                  auto resp = HttpResponse::newHttpJsonResponse(out);
                  resp->setStatusCode(k201Created);
                  // The answer_options INSERT is the last statement of the
                  // transaction; commit it and respond once the commit
                  // lands.
                  trans->setCommitCallback([=](bool) { (*callbackPtr)(resp); });
                } >> [=](const DrogonDbException& e) {
                  trans->rollback();
                  LOG_ERROR << fmt::format(
                      "QuestionController::submitQuestion answer_options "
                      "insert failed: {}",
                      e.base().what());
                  Json::Value err;
                  err["error"] = "database error";
                  auto resp = HttpResponse::newHttpJsonResponse(err);
                  resp->setStatusCode(k500InternalServerError);
                  (*callbackPtr)(resp);
                };
              }  // end question insert success lambda
              >> [=](const DrogonDbException& e) {
                  trans->rollback();
                  LOG_ERROR << fmt::format(
                      "QuestionController::submitQuestion question insert "
                      "failed: {}",
                      e.base().what());
                  Json::Value err;
                  err["error"] = "database error";
                  auto resp = HttpResponse::newHttpJsonResponse(err);
                  resp->setStatusCode(k500InternalServerError);
                  (*callbackPtr)(resp);
                };  // end question insert error lambda
        });  // end newTransactionAsync
  };

  if (!categoryId) {
    insertSubmission(std::nullopt);
    return;
  }

  // Resolve the optional category before inserting anything: it has to exist
  // and it has to be defined in the language the question is asked in.
  *dbClient << "SELECT id FROM categories "
               "WHERE id = $1::bigint AND language = $2::char(2)"
            << *categoryId << language >>
      [callbackPtr, insertSubmission, categoryId, language](const Result& r) {
        if (r.empty()) {
          Json::Value err;
          err["error"] = fmt::format(
              "Field 'category_id' does not reference an existing category of "
              "language '{}'",
              language);
          auto resp = HttpResponse::newHttpJsonResponse(err);
          resp->setStatusCode(k400BadRequest);
          (*callbackPtr)(resp);
          return;
        }
        insertSubmission(categoryId);
      } >>
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format(
            "QuestionController::submitQuestion category lookup failed: {}",
            e.base().what());
        Json::Value err;
        err["error"] = "database error";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k500InternalServerError);
        (*callbackPtr)(resp);
      };
}

// --- Answer-option submission workflow --------------------------------------
//
// Mirrors the question submission workflow above: a user files a *pending*
// submission, a question admin or super admin approves (the option is appended
// to the question) or rejects it. See DESIGN-answer-submission.md in the vote
// repository.

void QuestionController::submitAnswerOption(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback, int questionId) {
  auto jsonPtr = req->jsonObject();
  if (!jsonPtr) {
    Json::Value err;
    err["error"] = "No json object is found in the request";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return;
  }

  // --- Validation -----------------------------------------------------------
  // The proposed option is a single trimmed, non-empty text of at most 500
  // characters. Nothing else is accepted: the question is fixed by the URL.
  if (!(*jsonPtr).isMember("text") || !(*jsonPtr)["text"].isString()) {
    Json::Value err;
    err["error"] = "Field 'text' (string, non-empty) is required";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return;
  }
  const std::string text = trimText((*jsonPtr)["text"].asString());
  if (text.empty()) {
    Json::Value err;
    err["error"] = "Field 'text' (string, non-empty) is required";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return;
  }
  constexpr size_t kMaxAnswerOptionLength = 500;
  if (text.size() > kMaxAnswerOptionLength) {
    Json::Value err;
    err["error"] = "Field 'text' must be at most 500 characters";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k400BadRequest);
    callback(resp);
    return;
  }

  // The submitter is taken from the verified JWT, never from the request body.
  std::string user_id = req->attributes()->get<std::string>("user_id");
  if (user_id.empty()) {
    Json::Value err;
    err["error"] = "Unauthenticated";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k401Unauthorized);
    callback(resp);
    return;
  }

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));
  const int64_t qid = static_cast<int64_t>(questionId);

  // The question must exist and be approved. Pending/rejected questions are
  // hidden behind a 404, exactly like on the public read paths. The insert is
  // a single statement (a data-modifying CTE over the checked question), so
  // the lookup and the insert cannot drift apart.
  *dbClient << "WITH checked AS ("
               "    SELECT id, text, language FROM questions "
               "    WHERE id = $1::bigint AND submission_status = 'approved'"
               "), inserted AS ("
               "    INSERT INTO answer_submissions "
               "        (question_id, text, submission_status, submitted_by) "
               "    SELECT id, $2::text, 'pending', $3::uuid FROM checked "
               "    RETURNING id, question_id, text, submission_status, "
               "              created_at, submitted_by, reviewed_by, "
               "              reviewed_at"
               ") "
               "SELECT i.id, i.question_id, c.text AS question_text, i.text, "
               "       c.language, i.submission_status, i.created_at, "
               "       i.submitted_by, i.reviewed_by, i.reviewed_at "
               "FROM inserted i JOIN checked c ON c.id = i.question_id"
            << qid << text << user_id >>
      [callbackPtr](const Result& r) {
        if (r.empty()) {
          Json::Value err;
          err["error"] = "Question not found";
          auto resp = HttpResponse::newHttpJsonResponse(err);
          resp->setStatusCode(k404NotFound);
          (*callbackPtr)(resp);
          return;
        }
        auto resp =
            HttpResponse::newHttpJsonResponse(answerSubmissionToJson(r[0]));
        resp->setStatusCode(k201Created);
        (*callbackPtr)(resp);
      } >>
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format(
            "QuestionController::submitAnswerOption DB error: {}",
            e.base().what());
        Json::Value err;
        err["error"] = "database error";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k500InternalServerError);
        (*callbackPtr)(resp);
      };
}

void QuestionController::getMyAnswerSubmissions(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback) {
  std::string user_id = req->attributes()->get<std::string>("user_id");
  if (user_id.empty()) {
    Json::Value err;
    err["error"] = "Unauthenticated";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k401Unauthorized);
    callback(resp);
    return;
  }

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  auto handle = [callbackPtr](const Result& r) {
    Json::Value arr(Json::arrayValue);
    for (const auto& row : r) {
      arr.append(answerSubmissionToJson(row));
    }
    (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
  };
  auto onError = [callbackPtr](const DrogonDbException& e) {
    LOG_ERROR << fmt::format("getMyAnswerSubmissions DB error: {}",
                             e.base().what());
    Json::Value err;
    err["error"] = "database error";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k500InternalServerError);
    (*callbackPtr)(resp);
  };

  // Optional ?status=pending|approved|rejected filter; otherwise all of the
  // caller's submissions are returned.
  std::string status = req->getParameter("status");
  const std::string base =
      std::string("SELECT ") + kAnswerSubmissionColumns +
      " FROM answer_submissions s JOIN questions q ON q.id = s.question_id "
      "WHERE s.submitted_by = $1::uuid";
  if (!status.empty() &&
      (status == "pending" || status == "approved" || status == "rejected")) {
    *dbClient << base +
                     " AND s.submission_status = $2::text "
                     "ORDER BY s.created_at DESC"
              << user_id << status >>
        handle >> onError;
  } else {
    *dbClient << base + " ORDER BY s.created_at DESC" << user_id >> handle >>
        onError;
  }
}

void QuestionController::listAnswerSubmissions(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback) {
  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));

  auto handle = [callbackPtr](const Result& r) {
    Json::Value arr(Json::arrayValue);
    for (const auto& row : r) {
      arr.append(answerSubmissionToJson(row));
    }
    (*callbackPtr)(HttpResponse::newHttpJsonResponse(arr));
  };
  auto onError = [callbackPtr](const DrogonDbException& e) {
    LOG_ERROR << fmt::format("listAnswerSubmissions DB error: {}",
                             e.base().what());
    Json::Value err;
    err["error"] = "database error";
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(k500InternalServerError);
    (*callbackPtr)(resp);
  };

  // Optional ?status=pending|rejected filter; otherwise the full review queue
  // (everything that is not yet approved) is returned.
  std::string status = req->getParameter("status");
  if (!status.empty() && (status == "pending" || status == "rejected")) {
    *dbClient << std::string("SELECT ") + kAnswerSubmissionColumns +
                     " FROM answer_submissions s "
                     "JOIN questions q ON q.id = s.question_id "
                     "WHERE s.submission_status = $1::text "
                     "ORDER BY s.created_at DESC"
              << status >>
        handle >> onError;
  } else {
    *dbClient << std::string("SELECT ") + kAnswerSubmissionColumns +
                     " FROM answer_submissions s "
                     "JOIN questions q ON q.id = s.question_id "
                     "WHERE s.submission_status <> 'approved' "
                     "ORDER BY s.created_at DESC" >>
        handle >> onError;
  }
}

void QuestionController::approveAnswerSubmission(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback, int submissionId) {
  // Reviewed-by is taken from the verified admin JWT; clients cannot forge it.
  std::string admin_id = req->attributes()->get<std::string>("user_id");

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));
  const int64_t sid = static_cast<int64_t>(submissionId);

  auto respondWithError = [callbackPtr](const std::string& message,
                                        drogon::HttpStatusCode status) {
    Json::Value err;
    err["error"] = message;
    auto resp = HttpResponse::newHttpJsonResponse(err);
    resp->setStatusCode(status);
    (*callbackPtr)(resp);
  };

  // The submission is looked up first (like the question approval does), then
  // the writes happen in one transaction: the option is appended to the
  // question's answer_options and the status flips, so an approved submission
  // and a votable option can never drift apart. The pending guard in the
  // UPDATE makes a concurrent review of the same submission a no-op (409).
  *dbClient << std::string("SELECT ") + kAnswerSubmissionColumns +
                   " FROM answer_submissions s "
                   "JOIN questions q ON q.id = s.question_id "
                   "WHERE s.id = $1::bigint"
            << sid >>
      [=](const Result& submission) {
        if (submission.empty()) {
          respondWithError("answer submission not found", k404NotFound);
          return;
        }
        if (submission[0]["submission_status"].as<std::string>() != "pending") {
          respondWithError("the submission has already been reviewed",
                           k409Conflict);
          return;
        }

        dbClient->newTransactionAsync(
            [=](const std::shared_ptr<drogon::orm::Transaction>& trans) {
              if (!trans) {
                Json::Value err;
                err["error"] = "database timeout";
                auto resp = HttpResponse::newHttpJsonResponse(err);
                resp->setStatusCode(k500InternalServerError);
                (*callbackPtr)(resp);
                return;
              }

              // 1. Append the proposed option to the question.
              *trans << "INSERT INTO answer_options (question_id, text) "
                        "VALUES ($1::bigint, $2::text)"
                     << submission[0]["question_id"].as<long long>()
                     << submission[0]["text"].as<std::string>() >>
                  [=](const Result&) {
                    // 2. Flip the status. The pending guard keeps a
                    //    concurrent review from double-approving.
                    *trans << "UPDATE answer_submissions "
                              "SET submission_status = 'approved', "
                              "    reviewed_by = $2::uuid, "
                              "    reviewed_at = NOW() "
                              "WHERE id = $1::bigint AND "
                              "submission_status = 'pending' "
                              "RETURNING submission_status, reviewed_by, "
                              "          reviewed_at"
                           << sid << admin_id >>
                        [=](const Result& reviewed) {
                          if (reviewed.empty()) {
                            // A concurrent review flipped the status while
                            // this transaction was waiting: roll the option
                            // insert back and report the race.
                            trans->rollback();
                            respondWithError(
                                "the submission has already been reviewed",
                                k409Conflict);
                            return;
                          }
                          auto body = answerSubmissionToJson(submission[0]);
                          body["submission_status"] =
                              reviewed[0]["submission_status"]
                                  .as<std::string>();
                          body["reviewed_by"] =
                              reviewed[0]["reviewed_by"].as<std::string>();
                          if (!reviewed[0]["reviewed_at"].isNull()) {
                            body["reviewed_at"] =
                                reviewed[0]["reviewed_at"].as<std::string>();
                          }
                          auto resp = HttpResponse::newHttpJsonResponse(body);
                          trans->setCommitCallback(
                              [=](bool) { (*callbackPtr)(resp); });
                        } >>
                        [=](const DrogonDbException& e) {
                          trans->rollback();
                          LOG_ERROR << fmt::format(
                              "QuestionController::approveAnswerSubmission "
                              "update failed: {}",
                              e.base().what());
                          Json::Value err;
                          err["error"] = "database error";
                          auto resp = HttpResponse::newHttpJsonResponse(err);
                          resp->setStatusCode(k500InternalServerError);
                          (*callbackPtr)(resp);
                        };
                  } >>
                  [=](const DrogonDbException& e) {
                    trans->rollback();
                    LOG_ERROR << fmt::format(
                        "QuestionController::approveAnswerSubmission "
                        "answer_options insert failed: {}",
                        e.base().what());
                    Json::Value err;
                    err["error"] = "database error";
                    auto resp = HttpResponse::newHttpJsonResponse(err);
                    resp->setStatusCode(k500InternalServerError);
                    (*callbackPtr)(resp);
                  };
            });
      } >>
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format(
            "QuestionController::approveAnswerSubmission lookup failed: {}",
            e.base().what());
        Json::Value err;
        err["error"] = "database error";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k500InternalServerError);
        (*callbackPtr)(resp);
      };
}

void QuestionController::rejectAnswerSubmission(
    const HttpRequestPtr& req,
    std::function<void(const HttpResponsePtr&)>&& callback, int submissionId) {
  std::string admin_id = req->attributes()->get<std::string>("user_id");

  auto dbClient = app().getDbClient();
  auto callbackPtr =
      std::make_shared<std::function<void(const HttpResponsePtr&)>>(
          std::move(callback));
  const int64_t sid = static_cast<int64_t>(submissionId);

  // Flip the status with a pending guard, joined with the question so the
  // response is the full submission shape. A submission that is not pending
  // anymore (or does not exist) updates no row; a follow-up lookup tells the
  // two apart so the client gets 404 vs 409.
  *dbClient << "UPDATE answer_submissions s "
               "SET submission_status = 'rejected', "
               "    reviewed_by = $2::uuid, "
               "    reviewed_at = NOW() "
               "FROM questions q "
               "WHERE s.id = $1::bigint AND q.id = s.question_id AND "
               "      s.submission_status = 'pending' "
               "RETURNING s.id, s.question_id, q.text AS question_text, "
               "          s.text, q.language, s.submission_status, "
               "          s.created_at, s.submitted_by, s.reviewed_by, "
               "          s.reviewed_at"
            << sid << admin_id >>
      [callbackPtr, dbClient, sid](const Result& r) {
        if (!r.empty()) {
          (*callbackPtr)(
              HttpResponse::newHttpJsonResponse(answerSubmissionToJson(r[0])));
          return;
        }
        // No row updated: either unknown id or already reviewed. Ask which,
        // so the caller can tell a typo from a race.
        *dbClient << "SELECT 1 FROM answer_submissions WHERE id = $1::bigint"
                  << sid >>
            [callbackPtr](const Result& exists) {
              Json::Value err;
              if (exists.empty()) {
                err["error"] = "answer submission not found";
                auto resp = HttpResponse::newHttpJsonResponse(err);
                resp->setStatusCode(k404NotFound);
                (*callbackPtr)(resp);
                return;
              }
              err["error"] = "the submission has already been reviewed";
              auto resp = HttpResponse::newHttpJsonResponse(err);
              resp->setStatusCode(k409Conflict);
              (*callbackPtr)(resp);
            } >>
            [callbackPtr](const DrogonDbException& e) {
              LOG_ERROR << fmt::format(
                  "QuestionController::rejectAnswerSubmission existence "
                  "check failed: {}",
                  e.base().what());
              Json::Value err;
              err["error"] = "database error";
              auto resp = HttpResponse::newHttpJsonResponse(err);
              resp->setStatusCode(k500InternalServerError);
              (*callbackPtr)(resp);
            };
      } >>
      [callbackPtr](const DrogonDbException& e) {
        LOG_ERROR << fmt::format(
            "QuestionController::rejectAnswerSubmission DB error: {}",
            e.base().what());
        Json::Value err;
        err["error"] = "database error";
        auto resp = HttpResponse::newHttpJsonResponse(err);
        resp->setStatusCode(k500InternalServerError);
        (*callbackPtr)(resp);
      };
}
