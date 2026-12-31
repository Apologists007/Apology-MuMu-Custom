ALTER TABLE download_events ADD COLUMN ip_key TEXT;
CREATE INDEX download_events_ip ON download_events(ip_key,at) WHERE ip_key IS NOT NULL;
