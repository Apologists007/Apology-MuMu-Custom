CREATE TABLE diagnostic_requests (
    id TEXT PRIMARY KEY,
    activation_id TEXT NOT NULL REFERENCES activations(id),
    state TEXT NOT NULL CHECK(state IN ('pending','accepted','declined','cancelled','uploaded')),
    created_at INTEGER NOT NULL,
    expires_at INTEGER NOT NULL,
    uploaded_at INTEGER,
    report_key TEXT,
    report_digest TEXT
);
CREATE INDEX diagnostics_activation ON diagnostic_requests(activation_id,state,expires_at);
CREATE INDEX diagnostics_expiry ON diagnostic_requests(expires_at);
CREATE INDEX diagnostics_uploaded ON diagnostic_requests(uploaded_at);
