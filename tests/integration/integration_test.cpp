#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "integration_helpers.hpp"

using namespace test_helpers;

// When VOTE_BACKEND_NATIVE=1 the environment is provided by NativeStack
// (throwaway PostgreSQL cluster plus a natively started backend) instead of the
// Ansible/quadlet deployment. The default stays on Ansible: CI runs
// `ctest --preset test-release` with no override and must keep exercising the
// real deployment.
static bool running_natively() {
  return get_env("VOTE_BACKEND_NATIVE", "") == "1";
}

namespace {
std::unique_ptr<test_helpers::NativeStack> native_stack;
}  // namespace

GlobalTestFixture::GlobalTestFixture() {
  if (running_natively()) {
    const std::string base = get_env("VOTE_BACKEND_SRC", ".");
    native_stack = std::make_unique<test_helpers::NativeStack>(base);
    native_stack->start();
    maintenance_supported = native_stack->maintenance_configured();
  } else {
    // Resolve paths relative to the project source directory so it works
    // regardless of the working directory CTest sets.
    const char* src_dir = std::getenv("VOTE_BACKEND_SRC");
    std::string base = src_dir ? std::string(src_dir) : ".";
    std::string playbook = base + "/ansible/playbooks/deploy-local-test.yml";
    std::string roles_path = base + "/ansible/roles";
    run_ansible_playbook(playbook, roles_path);
    wait_for_http("127.0.0.1", 8848);
  }
  // Login as the pre-seeded super admin (Admin / 12345678). Besides the
  // super-admin endpoints, this identity is used for ordinary authenticated
  // requests whose tests depend on the Admin seed profile and answer history.
  access_token = login_only("127.0.0.1", 8848, "Admin", "12345678");
}

void GlobalTestFixture::set_maintenance(bool enabled) const {
  if (!maintenance_supported) {
    return;
  }
  native_stack->set_maintenance(enabled);
  // The flag is picked up per request, but give the gate a moment so a
  // following request cannot race a not-yet-visible file.
  std::this_thread::sleep_for(std::chrono::milliseconds{100});
}

GlobalTestFixture::~GlobalTestFixture() {
  if (running_natively()) {
    // Tear the scratch cluster and the backend down. Done before the static
    // native_stack below would, so the ordering is explicit.
    native_stack.reset();
    return;
  }
  std::system(
      "systemctl --user stop "
      "vote-backend@$(cat version.txt).service 2>/dev/null");
  std::system("systemctl --user stop drogon-postgres.service 2>/dev/null");
}

GlobalTestFixture global_fixture;
