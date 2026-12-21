-- 000009_user_roles.down.sql
--
-- The old schema cannot represent question administrators. Map only super
-- administrators back to is_admin=TRUE rather than silently giving question
-- administrators the old binary's full administrative privileges.

UPDATE users SET is_admin = (role = 'super_admin');

ALTER TABLE users DROP COLUMN role;
DROP TYPE user_role;
