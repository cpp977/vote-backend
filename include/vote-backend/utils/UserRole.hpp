#pragma once

#include <string_view>

namespace vote_backend::utils {

inline constexpr std::string_view USER_ROLE = "user";
inline constexpr std::string_view QUESTION_ADMIN_ROLE = "question_admin";
inline constexpr std::string_view SUPER_ADMIN_ROLE = "super_admin";

inline constexpr bool is_valid_user_role(std::string_view role) noexcept {
  return role == USER_ROLE || role == QUESTION_ADMIN_ROLE ||
         role == SUPER_ADMIN_ROLE;
}

inline constexpr bool is_super_admin(std::string_view role) noexcept {
  return role == SUPER_ADMIN_ROLE;
}

inline constexpr bool can_administer_questions(std::string_view role) noexcept {
  return role == QUESTION_ADMIN_ROLE || is_super_admin(role);
}

// Deployed Android clients understand only is_admin. Never set the legacy
// flag for question_admin: an older backend would interpret it as full admin.
inline constexpr bool has_legacy_admin_flag(std::string_view role) noexcept {
  return is_super_admin(role);
}

}  // namespace vote_backend::utils
