#pragma once

#include <drogon/HttpFilter.h>

/// Authenticates a JWT and allows question administrators and super
/// administrators to perform question-related administration.
class QuestionAdminAuthFilter
    : public drogon::HttpFilter<QuestionAdminAuthFilter> {
 public:
  void doFilter(const drogon::HttpRequestPtr& req,
                drogon::FilterCallback&& filterCb,
                drogon::FilterChainCallback&& nextCb) override;
};

/// Authenticates a JWT and restricts the route to super administrators.
class SuperAdminAuthFilter : public drogon::HttpFilter<SuperAdminAuthFilter> {
 public:
  void doFilter(const drogon::HttpRequestPtr& req,
                drogon::FilterCallback&& filterCb,
                drogon::FilterChainCallback&& nextCb) override;
};
