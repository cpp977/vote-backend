# AGENTS.md

## Overview

This is a c++ RESTful backend which uses the drogon c++ library.
It uses a postgresql database as storage.
Both the backend and the database are running in rootless podman containers using quadlets and systemd for orchestraction.
Monitoring (Beszel hub + agent) runs natively as systemd user services next to them, see [Monitoring](#monitoring-beszel).
Outbound heartbeat monitoring via healthchecks.io (roles/healthchecks) extends it with the dead man's switch that also fires when the host itself is down, see [Monitoring](#monitoring-beszel) as well.

For the **integration tests** there is also a container-free path that runs PostgreSQL and the backend natively, see [Run integration tests without containers](#run-integration-tests-without-containers). Use it whenever rootless podman is unavailable, for example inside a hardened agent sandbox where every mount is `nosuid` and `/run` is read-only: there `newuidmap` cannot gain `CAP_SETUID`, and the quadlet units have no user session to attach to.

## Ansible Playbooks

Three Ansible playbooks automate the main workflows. All target the `dev` group (localhost).

### Build & Test (native)

`ansible-playbook ansible/playbooks/build-and-test.yml`

This playbook handles the full native build and test pipeline:
1. Installs build prerequisites (clang, cmake, ninja, dev libraries) if missing
2. Configures the project with CMake (`ninja-multi-vcpkg` preset)
3. Builds both **Debug** and **Release** configurations
4. Runs all unit tests via ctest (Debug)
5. Checks code formatting with `clang-format`

### Deploy locally (persistent service)

`ansible-playbook ansible/playbooks/deploy-local.yml`

This playbook deploys the application into rootless Podman containers via quadlets for
running it as a real service. In addition to the database and backend it also stands up
an **nginx reverse proxy** that terminates TLS, so the backend is reachable over HTTPS:
- The PostgreSQL data directory is bind-mounted from `~/.local/share/vote-backend/postgres/18`
  (the `/18` suffix is required by PostgreSQL >= 18), so the database survives container restarts.
- A **self-signed TLS certificate** is generated locally by the role and stored under
  `~/.config/vote-backend/tls` (outside the git repository). Drop real CA-signed
  `fullchain.pem`/`privkey.pem` files there to replace it.
- nginx listens on host port **8443** (rootless) and proxies to the backend on the
  `vote.network`. The certificate is issued for `vote-backend.local`; add
  `vote-backend.local <host-ip>` to `/etc/hosts` so the name resolves. (A later `socat`
  forward from 443 → 8443 is not configured yet.)
- **Beszel** (metrics, history, alerts) is deployed as native systemd *user* services and
  exposed on the tailnet on port **8091** - see [Monitoring](#monitoring-beszel).
- **healthchecks.io heartbeat** (roles/healthchecks) probes `/health` every five minutes and
  pings out; a missed ping alerts even when this host is unreachable - same section.

Steps:
1. Builds the `Containerfile` image
2. Generates the self-signed certificate (persistent deployment only)
3. Installs quadlets (network, postgres, app, nginx) into the user systemd instance
4. Reloads the user systemd daemon
5. Starts and enables the database, backend, and nginx services
6. Deploys Beszel (hub + agent) and points `tailscale serve` at the hub

**Typical workflow**: run **build-and-test** first to validate changes natively, then run
**deploy-local** to (re)deploy the containerized application as a persistent service.

### Deploy locally (integration testing)

`ansible-playbook ansible/playbooks/deploy-local-test.yml`

This playbook is the old `deploy-local` deployment, kept for integration tests. It deploys
an ephemeral setup: the PostgreSQL data directory is **not** bind-mounted, so the database
is recreated from `migrations/` (plus the `seed/` fixtures) on every (re)deploy:
1. Builds the `Containerfile` image
2. Installs quadlets (network, postgres, app) into the user systemd instance
3. Reloads the user systemd daemon
4. Starts and enables the database and backend services

Use this for running the integration test suite (`ctest --preset test-debug`); the database
state is reset on each (re)deploy.

## Build, Lint & Test Commands on native hosts
- **Configure** `CXX=clang++ cmake --preset ninja-multi-vcpkg`
- **Build (Debug)**: `CXX=clang++ cmake --build --preset ninja-vcpkg-debug`
- **Build (Release)**: `CXX=clang++ cmake --build --preset ninja-vcpkg-release`
- **Run all tests** (Debug): `CXX=clang++ ctest --preset test-debug`
- **Run a single test** (Debug): `CXX=clang++ ctest --preset test-debug -R <TestName>`
- **Run all tests** (Release): `CXX=clang++ ctest --preset test-release`
- **Run a single test** (Release): `CXX=clang++ ctest --preset test-release -R <TestName>`
- **Check formatting**: `CXX=clang++ cmake --workflow --preset check-format`
- **Auto‑format**: `CXX=clang++ cmake --workflow --preset format`

## Run integration tests without containers

By default `ctest` runs the integration suite the long-standing way: the test
binary's fixture invokes `ansible/playbooks/deploy-local-test.yml`, which brings
up the podman/quadlet stack. CI depends on this and it is unchanged.

Where rootless podman is unavailable -- for example inside a hardened agent
sandbox where every mount is `nosuid` and `/run` is read-only, so `newuidmap`
cannot gain `CAP_SETUID` and the quadlet units have no user session -- the same
suite can run natively. Select it with the `test-native-*` presets:

```sh
CXX=clang++ cmake --build --preset ninja-vcpkg-debug
CXX=clang++ ctest --preset test-native-debug     # Debug
CXX=clang++ ctest --preset test-native-release   # Release
CXX=clang++ ctest --preset test-native-debug -R integration   # integration only
```

`VOTE_BACKEND_NATIVE=1` makes the fixture build the environment itself
(`NativeStack` in `tests/integration/integration_helpers.hpp`): a throwaway
PostgreSQL cluster via `initdb` in a `mktemp` directory, a `vote` database built
from `migrations/` and seeded from `seed/`, and the backend binary started
against it with `fork`/`exec`. Everything is torn down in the fixture
destructor. No wrapper script and no manual steps.

Prerequisites and gotchas:

- The PostgreSQL **server** binaries must be on `PATH` (`initdb`, `pg_ctl`,
  `psql`, `createdb`). The fixture checks and fails with a clear message.
- **The database is rebuilt on every run, and that is required.** The suite is
  order-dependent and mutates state (it registers users, answers questions,
  deactivates accounts), so reusing a database makes later runs fail. This
  mirrors `vote_backend_postgres_persistent: false` in the container path.
- The backend config is derived from the project's own `config.json` with the
  connection details overridden. Do not hand-assemble it: drogon reads several
  optional keys and a missing one surfaces only as a `Json::LogicError` at
  startup.
- `stats_min_answers` is forced to `1` and `age_bucket_size` to `10`; the
  statistics endpoints would otherwise answer `insufficient_data`, and several
  tests hardcode a bucket width of 10.
- Set `VOTE_BACKEND_NATIVE_KEEP=1` to keep the scratch directory (cluster,
  generated `config.json`, `backend.log`, `pg.log`) for inspection. On a
  startup failure the fixture already prints the backend log tail.
- If the build fails with `unable to read $HOME`, the environment is missing
  `HOME`; prefix the command with `HOME=/home/<user>`.

## Continuous integration

Two independent workflows, so that the container image build is not on the
critical path of every test run:

| Workflow | Triggers | What it does |
| --- | --- | --- |
| `hosted-pure-workflow.yml` | every push and pull request | Configures once (vcpkg `x-gha` binary cache + `actions/cache` for the vcpkg checkout), checks formatting, builds Release and runs `ctest --preset test-native-release`. No containers, no Ansible, no vault. |
| `container-image.yml` | commits to `main`, `workflow_dispatch` | Builds the `Containerfile` with `podman build` (no docker), checks that the runtime stage can load the binary, then runs `ctest --preset test-release -R '^integration$'`, which deploys through `ansible/playbooks/deploy-local-test.yml` (migrations, seed data, quadlet services) and tests the real backend container. |

Consequences worth knowing before editing either file:

- The quadlet/systemd/Ansible deployment path only runs on `main`, after the
  merge. A deployment that breaks is therefore fixed with a follow-up commit
  rather than blocking every pull request.
- The native build inside `container-image.yml` exists only to produce the
  integration test binary; ctest drives the deployment, not the other way round.
- The image is built twice in that workflow on purpose: the explicit
  `podman build` populates buildah's layer cache, so the rebuild the playbook
  performs (`vote_backend_rebuild_image: true`) is a cache hit instead of a
  second compile of the dependency set.
- The `Containerfile` dependency stage is fed by `vcpkg.json` and `ports/` only,
  never by `src/`, `include/` or `tests/`. That is what keeps a source change from
  recompiling drogon inside the image, and it is what a future registry cache
  (`podman build --cache-to/--cache-from`) would restore. Moving a `COPY` of the
  sources into that stage undoes it.
- `VCPKG_BINARY_SOURCES` is set to `clear;files,${{ github.workspace }}/.vcpkg-binary-cache,readwrite` outside the default branch on
  purpose: a cache entry written by a `pull_request` run is scoped to
  `refs/pull/<n>/merge` and can never be restored by another run.

## Monitoring (Beszel)

One paragraph of intent: host and container metrics with history and threshold alerts, viewable
from an Android home-screen icon over Tailscale, with **no monitoring inside a container** and no
container-to-host network path. Everything is passive - neither the C++ backend nor PostgreSQL is
instrumented.

| Component | How it runs | Endpoint |
| --- | --- | --- |
| Beszel **hub** (UI, history, alert rules) | native systemd **user** service `beszel-hub.service` | `127.0.0.1:8090`, exposed as `https://<host>.<tailnet>.ts.net:8091` by `tailscale serve` |
| Beszel **agent** (the sensor) | native systemd **user** service `beszel-agent.service` | no listener: it dials **out** to `HUB_URL=http://127.0.0.1:8090` (WebSocket mode) |
| nginx | unchanged | 8443 - **not** in the monitoring path |

Role: `ansible/roles/beszel` (tag `monitoring`), part of `deploy-local.yml` and `deploy.yml`,
skipped when `vote_backend_beszel_enabled: false`. The only external tool it needs is `ssh-keygen`
(openssh client) for the hub's keypair. To run it on its own:

```sh
ansible-playbook ansible/playbooks/deploy-local.yml --tags monitoring
```

Why native user services and not containers:

- A container agent would need a container-to-host path to read `/proc`, the cgroup hierarchy and
  the rootless `podman.sock`, and without `Network=host` it would only see its own network
  namespace.
- The agent shares the user systemd bus with the quadlets and reads the host's real interfaces.
- Cost: no package management, so the release is **pinned** (`vote_backend_beszel_version` plus a
  sha256 per architecture in `group_vars/all.yml`) and both tarballs are verified on download.
  Never use `beszel update` / `beszel-agent update`; they defeat the pin.

Bootstrap is fully automated, there is no "add system" step in the UI:

- The role creates the hub's SSH keypair once (`~/.local/share/beszel/id_ed25519`, with
  `ssh-keygen`) and hands the public half to the agent as `KEY`. That key is **mandatory in every
  mode** - the agent loads it before it chooses between WebSocket and SSH - even though WebSocket
  mode never uses it. The hub parses an existing key instead of replacing it, so the two stay
  consistent.
- The superuser is created with `beszel superuser upsert` (the hub is stopped first, because the
  command opens the database directly).
- The **first regular user** is then created through the hub's API with that superuser. This is not
  optional: the `config.yml` sync assigns the system to the first entry of the `users` collection
  and rejects a system with an empty user list (`users: cannot be blank`). A superuser does not
  count - it lives in the separate `_superusers` collection - and anonymous registration is
  disabled (`users.createRule` is null unless `USER_CREATION=true`).
- Only now is `config.yml` rendered into the hub's data directory, followed by a hub restart. The
  hub reads that file on every start and **deletes systems not listed in it**, so it is the single
  definition of what is monitored; it carries the system's fingerprint token, which is the same
  value the agent presents. That pairing is the whole handshake.

Generated secrets are **not** committed: the agent token and the hub admin password are generated
once into `~/.config/beszel/` (mode 0600) and read back on later runs, which is what makes the role
idempotent. Set `vote_backend_beszel_agent_token` / `vote_backend_beszel_hub_admin_password` (e.g.
from the vault) to supply your own. Back up `~/.local/share/beszel` (history, alert rules) and
`~/.config/beszel` (secrets) together.

Notifications go out through the public **ntfy** relay as a Shoutrrr URL built from
`vault_beszel_ntfy_topic` (`vote_backend_beszel_ntfy_url`); the role appends it to the first user's
`webhooks` list in `user_settings`, creating that record if the UI never has. The topic name is the
only credential - there is no account - so it is vaulted and backed up with the secrets; the
`no_log` on those tasks is what keeps it out of the run output. Which alerts fire is *not* managed
here: rules are enabled per system in the hub UI.

What it does and does not see:

- Containers: yes, through the rootless podman socket (`DOCKER_HOST=unix://%t/podman/podman.sock`),
  including their health status.
- Per-container CPU/memory: only if the user slice has the controllers delegated. Check
  `cat /sys/fs/cgroup/user.slice/user-$(id -u).slice/user@$(id -u).service/cgroup.controllers`;
  the role warns when `cpu`/`memory` are missing.
- **systemd services: system units only.** The agent's systemd monitoring uses the *system* bus, so
  the user units the quadlets live in are not listed there - container status is what covers them.
- Linger must be enabled (`loginctl enable-linger <user>`), otherwise the user services die at
  logout; the role does it.

### Outbound heartbeat: healthchecks.io + ntfy OnFailure (`roles/healthchecks`)

Beszel runs *on* this host, so it cannot report the host itself being down. [healthchecks.io](https://healthchecks.io/docs/http_api/)
is a dead man's switch: the host pings out (`GET https://hc-ping.com/<uuid>`, `.../start`,
`.../fail`, `.../<exit-status>`), stays silent the rest of the time, and healthchecks.io
alerts on its own channels when `period + grace` passes without a ping. Two checks, created
**manually** in the web UI (like Beszel alert rules; the Management API is not used yet):

| Check | Schedule in healthchecks.io | Suite pings it |
| --- | --- | --- |
| `vote-backend heartbeat` | Simple: period **5 min**, grace **10 min** | `vote-backend-healthcheck.{timer,service}` every 5 min |
| `vote-backend db-maintenance` | OnCalendar `*-*-* 00:00:00`, tz = host tz, grace **1 h** | `db-maintenance.service` daily (~00:00) |
| `vote-backend db-backup` | OnCalendar `*-*-* 02,14:00:00`, tz = host tz, grace **2 h** | `db-backup.service` every 12 h (see [Database backup](#database-backup-rolesdb-backup)) |

The timers are systemd **user** units, deployed by `roles/healthchecks` (tags
`[monitoring, healthchecks]`, part of `deploy-local.yml`/`deploy.yml`, skipped when
`vote_backend_healthchecks_enabled: false`; the integration-test playbook turns it off like
Beszel - an ephemeral stack pinging the real checks would mask a real outage):

- **Heartbeat** (is a dead man's switch: the host pings out (`GET https://hc-ping.com/<uuid>`, `.../start`,
`.../fail`, `.../<exit-status>`), stays silent the rest of the time, and healthchecks.io
alerts on its own channels when `period + grace` passes without a ping. Three checks, created
  end-to-end through nginx on loopback (`curl --cacert <tls_dir>/fullchain.pem --resolve
  <server_name>:8443:127.0.0.1`). Loopback + `--resolve` keeps it independent of `/etc/hosts`
  and public DNS, SNI/hostname stay intact so the deployed certificate verifies (self-signed
  in dev, Let's Encrypt in prod), and the probe catches backend, database *and* nginx - the
  backend port is not published on the host in persistent deployments, and a probe bypassing
  nginx would miss a dead reverse proxy. `/health` is maintenance-gate-exempt, so an announced
  window is not an outage. Success pings the bare URL; a failed probe pings `<url>/fail` and
  exits 1. `Persistent=true` fires a missed tick right after boot.
- **Maintenance**: `db-maintenance.sh` pings `<url>/start`, runs its three tasks independently
  as before, then pings the bare URL - or `<url>/<failed-count>` and **exits 1** when any task
  failed. Before this, the script always exited 0, so no failure hook could ever fire. If
  `vote_backend_db_maintenance_schedule` changes, update the check's OnCalendar expression
  (kept in `vote_backend_healthchecks_db_maintenance_schedule`) to match.
- **Direct ntfy push on failure**: both services carry
  `OnFailure=notify-failure@<unit>.service`; the template instance is the failed unit, and
  `notify-failure.sh` publishes to `https://ntfy.sh/<topic>` (same vaulted topic as Beszel,
  `vote_backend_ntfy_publish_url`) with the `journalctl` command to inspect. It is throttled
  per unit (`vote_backend_failure_notify_cooldown_seconds`, default 1 h, state under
  `~/.local/share/vote-backend/failure-notifications/`) so a down backend pushes once an hour,
  not every heartbeat tick - the healthchecks.io `/fail` ping still alerts immediately, so
  the cooldown only throttles ntfy. The handler unit itself has no `OnFailure=` (no loops).

Ping URLs are secrets (whoever holds one can spoof "up"), so they are **vault variables**,
never committed, and land only in mode-0600 env files (`no_log` tasks, like the Beszel topic):

```sh
ansible-vault edit ansible/inventory/group_vars/prod/vault.yml
# vault_healthchecks_backend_ping_url:        "https://hc-ping.com/<uuid>"
# vault_healthchecks_db_maintenance_ping_url: "https://hc-ping.com/<uuid>"
```

Each environment needs its **own pair of checks** - a dev heartbeat must never satisfy the prod
check. Until a pair exists for an inventory group, set `vote_backend_healthchecks_enabled:
false` in that group's `vars.yml`; with it enabled, both roles assert the two URLs and fail
naming the missing variable. Pings use `curl -fsS -m 10 --retry 5 -o /dev/null` and check the
body is `OK` (healthchecks.io also answers unknown UUIDs with 200, so a wrong/rotated URL
surfaces as a journal warning plus the check going down on silence). Failure coverage:
backend/DB/nginx down → probe fails → `/fail` + ntfy + Beszel; host down → silence →
healthchecks.io after grace; one maintenance task fails → `/<count>` + ntfy, other tasks
still ran.

## Database backup (`roles/db-backup`)

`db-backup.{timer,service}` (tags `[backup, db]`, part of `deploy-local.yml`/`deploy.yml`
when `vote_backend_db_backup_enabled` is true; the integration-test playbook disables it)
takes a logical backup of the `vote` database every 12 h by default
(`vote_backend_db_backup_schedule: "*-*-* 02,14:00:00"`, `Persistent=true`):

- **Format**: one `pg_dump -Fc --no-owner --no-privileges` custom-format file, streamed out
  of the `drogon-postgres` container (`podman exec`) as the dedicated `vote_backup` role
  (member of `pg_read_all_data`; created by `roles/db-users`, password from
  `vault_db_backup_password`). Online and consistent (pg_dump snapshot); no PostgreSQL client
  is needed on the host.
- **Keep-1 rotation (data protection)**: the dump goes to a temp file *in the target
  directory* (0600), is verified with the container's `pg_restore --list` and fsynced, and
  only then atomically renamed over the fixed name (`vote_backend_db_backup_filename`,
  default `vote-backup.dump`) - the rename deletes the previous backup. A `flock` guards
  against overlapping runs. Any failure before the rename (dump error, empty file, failed
  verification, unmounted target) leaves the previous, known-good backup untouched, pings
  the check `/1`, exits 1 (→ `OnFailure` ntfy push like the other units) and alerts by
  silence after `period + grace`. A `<filename>.sha256` sidecar validates the live file
  (`sha256sum -c` inside the target directory). Worst-case loss is 12 h of changes, and
  the replaced backup is unrecoverable by design; `pg_restore --list` proves the archive
  is structurally sound, not that a full restore works - drill a restore periodically.
  Deleting is unlink, not secure erase (meaningless on flash) - confidentiality of a
  removable stick comes from volume encryption (LUKS), not wiping.
- **Target directory** (`vote_backend_db_backup_target_dir`): a host directory on
  devel/stage (default `~/.local/share/vote-backend/backups`, mode 0700; it holds password
  hashes, so treat it accordingly). On prod it will be a directory on an external USB drive:
  set `vote_backend_db_backup_require_mount: true` and
  `vote_backend_db_backup_mountpoint` there - then both the role and the script refuse a
  target that is not an existing mountpoint (the role never creates the mountpoint
  directory on the internal disk), so a missing stick fails loudly instead of silently
  backing up to the wrong disk. **Prod is not provisioned yet**: `group_vars/prod/vars.yml`
  disables the role until the USB mountpoint/encryption and the prod vault entries exist.
- **Healthchecks**: the `vote-backend db-backup` check (OnCalendar
  `*-*-* 02,14:00:00`, host tz, grace **2 h**, one per environment) is pinged `/start` up
  front, bare on success, `/1` on failure; `vault_healthchecks_db_backup_ping_url` must be
  vaulted per environment (0600 env file) or deploys with healthchecks enabled assert-fail.
  Run it manually any time with `systemctl --user start db-backup.service`.

**Restore** (manual by design - the schema is owned by golang-migrate and by the
`vote_migration` role, so a full-object restore as `postgres` would recreate objects under
the wrong owner and break the model; restore data only, into a migrated database):

```sh
# 1. Stop the backend (maintenance window), then ensure the schema exists at the
#    backup's version: fresh container -> run migrations (roles/db-migrate)
#    up to that version, or current HEAD for a same-version backup.
# 2. Restore (reference data ships in the migrations, so exclude it - it is in
#    the dump too and would collide):
podman exec -i -e PGPASSWORD=<postgres-password> drogon-postgres \
  pg_restore -U postgres -d vote --data-only --disable-triggers \
  -T countries -T languages -T regions < <backup-dir>/vote-backup.dump
#    Restoring into a non-empty database: TRUNCATE the application tables first
#    (or drop and recreate the database, re-run migrations, then load data).
# 3. Start the backend, verify GET /health, smoke-test a login.
```

The dumps are made with `--no-owner --no-privileges`, so a data-only restore recreates
data under the migrated schema's existing owners/grants; sequences are restored with the
data. A full-object restore into an empty database (`pg_restore --no-owner
--no-privileges`) also works mechanically but leaves objects owned by the restoring role -
re-run `roles/db-users` + `roles/db-migrate` afterwards to realign ownership and grants.

## Health endpoint

`GET /health` is the probe target (container `HEALTHCHECK`, and any external monitor later). It is
unrestricted and performs a trivial `SELECT 1`, so *200* means the process is serving **and** the
database answers; a *503* with `{ "status": "error" }` means it does not. Like the two maintenance
endpoints it is **exempt from the maintenance gate** in `src/main.cpp` and in the nginx template -
a probe that failed throughout an announced window would report an outage for a deployment that is
behaving exactly as intended.

## Version

The project version is defined **once** in `CMakeLists.txt` via `project(vote-backend VERSION ...)`.
CMake generates `version.txt` at configure time; the Ansible deployment and quadlet template
(`quadlets/vote-backend@.container.j2`) derive their image tag from it. The same value is baked into
the binary as the `VOTE_BACKEND_VERSION` compile definition, which is what the unrestricted
`GET /version` endpoint reports — the container image ships no `version.txt`, so the endpoint must not
read one at runtime.

## Build container (compilation included)
- `CXX=clang++ cmake --preset ninja-multi-vcpkg` (generates `version.txt`)
- `podman build -f Containerfile --tag vote-backend:"$(cat version.txt)" .`

## Start/Stop the backend
- **Start** `systemctl --user start vote-backend@"$(cat /path/to/version.txt)".service`
- **Restart** `systemctl --user restart vote-backend@"$(cat /path/to/version.txt)".service`
- **Stop** `systemctl --user stop vote-backend@"$(cat /path/to/version.txt)".service`

## Database migrations

The schema is owned by **golang-migrate**. `migrations/` is the only definition
of it; nothing else creates tables. The PostgreSQL container deliberately has
nothing mounted into `/docker-entrypoint-initdb.d`, because init scripts only
run while a cluster is being created and therefore can never upgrade an existing
database.

```
migrations/
  000001_init.up.sql        / .down.sql    core schema (questions, answers, votes)
  000002_auth.up.sql        / .down.sql    users, tokens, countries reference data
  000005_regions.up.sql     / .down.sql    ISO 3166-2 reference data
  000006_optional_question_category.up.sql / .down.sql  nullable submission category
  000007_answer_submissions.up.sql / .down.sql          answer-option review workflow
  000008_maintenance_windows.up.sql / .down.sql         maintenance announcements
  000009_user_roles.up.sql  / .down.sql    user/question_admin/super_admin roles
seed/
  seed_data.sql                            demo categories/questions
  test_data.sql                            users and votes the tests log in with
```

- **migrations/** holds schema *and* the reference data the application cannot
  work without (`countries`, `regions`). It runs once per database, in version
  order, and each file plus its version bump is one transaction.
- **seed/** holds fixture data. It is not part of the schema, is applied by the
  integration-test playbook and the container-free test path only, and must
  never reach a persistent deployment (the seeded users have well-known
  passwords).

### Rules

1. A schema change is always a **new** migration. Never edit a migration that
   has been applied anywhere - fix it forward.
2. Write the `.down.sql` too, but treat deployed databases as forward-only: the
   rollback of a live deployment is a `pg_dump` restore, not `migrate down`.
3. Make migrations **expand/contract** so the currently running binary keeps
   working: add the nullable column first, backfill, drop the old one in a later
   migration. Migration `000009_user_roles` is the expand phase for `role`: it
   backfills existing admins as `super_admin` but deliberately retains the
   deprecated `is_admin` column. Drop that column only in a later contract
   migration after every supported binary has stopped reading it. Database
   cleanup is separate from the ongoing legacy Android JWT/JSON compatibility
   described below; do not conflate the two removal decisions.
4. New migrations are numbered sequentially:
   `migrate create -seq -ext sql -dir migrations add_<thing>`. Zero-padded
   prefixes keep a plain sort equal to the version order.

### Applying

The deploy playbooks do it for you: `roles/db-migrate` copies `migrations/` to
`~/.local/share/vote-backend/migrations`, runs the pinned `migrate/migrate`
container on the `vote` network as the `vote_migration` role, and restarts
`vote-backend` only when the version actually moved. To run just that step:

```sh
ansible-playbook ansible/playbooks/deploy-local.yml --tags migrate
```

Handy equivalents against the running container (note `-path` and that
golang-migrate's subcommand comes last):

```sh
# current version
podman run --rm --network vote \
  -v "$HOME/.local/share/vote-backend/migrations:/migrations:ro,Z" \
  docker.io/migrate/migrate:v4.19.0 \
  -path /migrations -database 'postgres://vote_migration:<pw>@drogon-postgres:5432/vote?sslmode=disable' version

# create a new migration
podman run --rm -v "$PWD:/src" docker.io/migrate/migrate:v4.19.0 \
  create -seq -ext sql -dir /src/migrations add_<thing>
```

`vote_backend_db_migration_password` is vaulted; use `--ask-vault-pass` and take
the password from the vault rather than pasting it into shell history.

### Databases that predate the framework

A cluster created from the old `sql/` init scripts has the schema but no
`schema_migrations` table. The db-migrate role detects that by asking the
database directly (marker tables, not the tool's exit status) and **baselines**
it at `vote_backend_migrate_baseline_version` (5 - the last migration those
scripts contained) by creating golang-migrate's own bookkeeping table
(`schema_migrations(version bigint PRIMARY KEY, dirty boolean)`) with that single
row, then applies only the newer migrations. Writing the row directly rather
than with `migrate force` is deliberate: `force` updates a table it expects to
exist, so it fails on a database that has never been tracked - which is exactly
the case it is meant for. Nothing is replayed into a populated database.

The bookkeeping table ends up **owned by the migration role**, because
golang-migrate writes the applied version into it: a `schema_migrations` created
by anything else (a manual `CREATE TABLE`, or a baselining attempt that ran as
`postgres`) leaves `vote_migration` unable to write, and `up` fails with
`permission denied for table schema_migrations`. The role re-aligns ownership on
every run, which is a no-op once it holds. Verify the assumption before trusting
it:

```sh
podman exec drogon-postgres psql -U postgres -d vote -tAc \
  "SELECT to_regclass('public.users') IS NOT NULL,
          EXISTS (SELECT 1 FROM regions WHERE code = 'DE-BE')"
```

Those init scripts ran as the cluster's bootstrap superuser, so every table on
such a database belongs to `postgres` -- and only the owner may `ALTER TABLE`.
The same adoption step therefore hands the objects in `public` (tables, and with
them their indexes and serial sequences, plus the enum types) over to the
migration role before the migrations run. It is idempotent: a database built by
the migration role has nothing to hand over.

A migration that fails leaves the database **dirty** (`schema_migrations.dirty =
t` at the version it attempted) and every later run is refused with "Dirty
database version N". Recovery is to fix the cause, clear the flag at the last
version that really is in the database, and re-run with `--tags migrate`:

```sh
podman exec -i drogon-postgres \
  psql -U postgres -d vote -v ON_ERROR_STOP=1 -c \
  "UPDATE schema_migrations SET dirty = false WHERE version = 5"
```

Check `SELECT version, dirty FROM schema_migrations` first: the version to keep
is the one that actually applied, which is not necessarily the version the failed
run recorded.

A fresh persistent deployment ends up with an empty database and no users: the
fixtures are not loaded there. Create the first account through
`POST /register`, then make it a super admin by direct database query:

```sh
podman exec drogon-postgres psql -U postgres -d vote \
  -c "UPDATE users SET role = 'super_admin' WHERE username = '<name>'"
```

### User roles

`users.role` is a `user_role` enum with three values:

- **`user`**: ordinary registration, profile, submission, and voting access.
  Registration always creates this role; clients cannot self-assign a role.
- **`question_admin`**: question-related administration only: question and
  answer-submission review/approval/rejection, question text changes, answer
  inspection, and question deletion under `/admin/questions/*` and
  `/admin/answer-submissions/*`.
- **`super_admin`**: inherits question-admin permissions and additionally sees
  users, activates/deactivates users, announces/cancels maintenance windows,
  and promotes users to question admin.

A super admin promotes a regular user with
`POST /admin/users/{id}/question-admin` (no body). The operation is idempotent
for a question admin, returns 404 for an unknown user, and returns 409 instead
of modifying a super admin. There is no generic role-edit endpoint and **no
HTTP endpoint that can create a super admin**; only direct SQL can do that.

Access tokens carry a `role` snapshot. After promotion or activation changes,
the user must log in again or refresh; `/refresh` reads the current role and
`is_active` from the database. Already-issued access tokens do not change until
they expire. See `API_DOCUMENTATION.md` for the complete endpoint matrix.

### Legacy Android compatibility

Android app updates cannot be scheduled as a flag day, so legacy and role-aware
clients are supported concurrently:

- Access tokens contain both `role` and `is_admin`. The legacy flag is true only
  for `super_admin`, never for `question_admin`; an older backend must never
  interpret a question-admin token as full admin.
- Role filters accept a token with no `role` claim and `is_admin: true` as a
  legacy `super_admin` snapshot. A present `role` claim always wins over a
  conflicting legacy flag.
- Registration, `/me`, profile-update, user-list, and user-detail JSON carry
  `is_admin` alongside `role`. Refresh issues dual-claim tokens, allowing an
  older app to continue after its access token expires.
- This compatibility is ongoing, not a scheduled deprecation window. Removing
  it requires a separate client-support policy; do not remove it merely because
  the database's old `is_admin` column is eventually dropped.

## Database

The postgresql database runs in a container named `drogon-postgres`

Useful commands:

- **Check if running**: `podman ps --filter name=drogon-postgres --format "{{.Names}} {{.Status}}"`
- **Start postgresql container**: `podman run --name drogon-postgres --rm -e POSTGRES_PASSWORD=secret -e POSTGRES_DB=vote -p 5432:5432 -d postgres:18`
  (the schema is applied afterwards by `roles/db-migrate`, not by this command)
- **Stop postgresql container**: `podman stop drogon-postgres`
- **Execute postgresql command**: `podman exec drogon-postgres psql -U postgres -d vote -c "<command>"`
- **Example command** (list all tables): `podman exec drogon-postgres psql -U postgres -d vote -c "SELECT * FROM information_schema.tables WHERE table_schema = 'public';"`
- **Example command** (list metadata of table `questions`): ` podman exec drogon-postgres psql -U postgres -d vote -c "\d questions"`

## Code Style Guidelines
- **Formatting**: Use `clang-format` (C++23) with the project's default style; run `CXX=clang++ cmake --workflow --preset check-format` before committing.
- **Imports**: Prefer angle‑bracket includes for external libs (`<drogon/...>`) and quotes for project headers (`"vote-backend/..."`).
- **Naming**:
  - Types & classes: `PascalCase` (e.g., `QuestionController`).
  - Variables & functions: `snake_case`.
  - Constants: `UPPER_SNAKE_CASE`.
- **Types**: Enable `C++23`; avoid raw pointers, prefer `std::unique_ptr`/`std::shared_ptr` and `std::optional` where appropriate.
- **Error handling**: Throw exceptions for unrecoverable errors; use `try/catch` at request boundaries and return proper HTTP error codes.
- **Comments**: Doxygen‑compatible block comments for public APIs; line comments for implementation details.
- **Testing**: Write unit tests with doctest; each test file mirrors the source file name with `_test.cpp` suffix.
- **Linting**: Run `clang-tidy <SOURCE>` for static analysis.
- **Commit**: Ensure `git diff --check` passes, format is clean, and all tests succeed before pushing.
