-- 000008_maintenance_windows
--
-- Announced maintenance windows. This table is the *plan*, not the switch: the
-- running 503 is driven by the maintenance flag file the reverse proxy (or the
-- in-process gate) tests, so an announcement can never take the deployment
-- down and an operator can still open a window without touching the database.
--
-- The frontend polls GET /maintenance/schedule and shows a banner while the
-- current time is before starts_at. There is deliberately no free-text reason
-- column: the wording is fixed and localized in the client, and the timestamps
-- already carry the only information a user can act on.
--
-- Cancellation is soft (cancelled_at) to keep the history an administrator
-- sees; the db-maintenance job purges rows that ended long ago.

CREATE TABLE maintenance_windows (
    id           BIGSERIAL PRIMARY KEY,
    starts_at    TIMESTAMPTZ NOT NULL,
    ends_at      TIMESTAMPTZ NOT NULL,
    created_by   UUID REFERENCES users(id) ON DELETE SET NULL,
    created_at   TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    updated_at   TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    cancelled_at TIMESTAMPTZ,
    CONSTRAINT ck_maintenance_windows_period CHECK (ends_at > starts_at)
);

-- The only query the application runs against this table asks for the windows
-- that are upcoming or current, so the partial index keeps it small.
CREATE INDEX ix_maintenance_windows_upcoming
    ON maintenance_windows (starts_at, ends_at)
    WHERE cancelled_at IS NULL;