CREATE INDEX IF NOT EXISTS diagnostics_history ON diagnostic_requests(activation_id,created_at DESC,id DESC);
