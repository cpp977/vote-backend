-- 000007_answer_submissions
--
-- Users can propose new answer options for existing (approved) questions. A
-- proposal is stored here as a *pending* submission and goes through the same
-- moderation lifecycle as a question submission: an administrator approves it
-- (the text is appended to the question's answer_options) or rejects it (the
-- row is kept for the retention period and purged by the db-maintenance job).
-- See DESIGN-answer-submission.md in the vote repository.

CREATE TABLE answer_submissions (
    id                BIGSERIAL PRIMARY KEY,
    question_id       BIGINT NOT NULL
        REFERENCES questions(id) ON DELETE CASCADE,
    text              TEXT NOT NULL,
    submission_status TEXT NOT NULL DEFAULT 'pending'
        CHECK (submission_status IN ('pending', 'approved', 'rejected')),
    submitted_by      UUID REFERENCES users(id) ON DELETE SET NULL,
    reviewed_by       UUID REFERENCES users(id) ON DELETE SET NULL,
    reviewed_at       TIMESTAMPTZ,
    created_at        TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX ix_answer_submissions_status
    ON answer_submissions (submission_status);
CREATE INDEX ix_answer_submissions_question
    ON answer_submissions (question_id);
CREATE INDEX ix_answer_submissions_submitted_by
    ON answer_submissions (submitted_by);