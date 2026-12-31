CREATE TABLE license_key_archive(license_id TEXT PRIMARY KEY REFERENCES licenses(id), digest TEXT NOT NULL, ciphertext TEXT NOT NULL);
CREATE INDEX licenses_created_page ON licenses(created_at,id);
CREATE INDEX licenses_customer_created_page ON licenses(customer_id,created_at,id);
