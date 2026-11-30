-- 000008_maintenance_windows (down)
--
-- Deployed databases are forward-only; this exists for a scratch cluster that
-- never served traffic.

DROP TABLE IF EXISTS maintenance_windows;