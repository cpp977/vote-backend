-- 000007_answer_submissions.down.sql
--
-- Drops the answer-submission table. Rows are only lost, never restored:
-- approved submissions live on as answer_options rows, which this migration
-- deliberately leaves in place.

DROP TABLE answer_submissions;