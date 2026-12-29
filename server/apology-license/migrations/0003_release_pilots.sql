ALTER TABLE releases ADD COLUMN pilot_license_id TEXT REFERENCES licenses(id);
