-- 000009_user_roles.up.sql
--
-- Replace the binary admin flag with an explicit role. Existing administrators
-- become super administrators so their current privileges are preserved.
-- is_admin is intentionally kept for this expand phase: the previously
-- deployed binary can still read it while the new binary is rolled out. A
-- later contract migration can drop it once no supported binary uses it.

CREATE TYPE user_role AS ENUM ('user', 'question_admin', 'super_admin');

ALTER TABLE users ADD COLUMN role user_role;

UPDATE users
SET role = CASE
    WHEN is_admin THEN 'super_admin'::user_role
    ELSE 'user'::user_role
END;

ALTER TABLE users
    ALTER COLUMN role SET DEFAULT 'user',
    ALTER COLUMN role SET NOT NULL;

COMMENT ON COLUMN users.role IS
    'Authorization role: user, question_admin, or super_admin';
COMMENT ON COLUMN users.is_admin IS
    'Deprecated expand/contract compatibility column; use role instead';
