import { readFileSync } from 'node:fs';
import { DatabaseSync } from 'node:sqlite';

const db = new DatabaseSync(':memory:', { enableForeignKeyConstraints: false });
try {
  db.exec(readFileSync(process.argv[2], 'utf8'));
  if (db.prepare('PRAGMA integrity_check').get().integrity_check !== 'ok' ||
      db.prepare('PRAGMA foreign_key_check').get()) {
    throw Error('Restored copy failed SQLite integrity checks');
  }
  const policy = db.prepare("SELECT min_build FROM product_policy WHERE product='apology.windows'").get();
  const signing = db.prepare('SELECT kid, generation FROM signing_policy WHERE id=1').get();
  if (!policy || !signing?.kid.startsWith('lic-prod-') || signing.generation < 1) {
    throw Error('Restored database is missing production policy or signing state');
  }
  for (const table of ['customers', 'licenses', 'grants', 'activations', 'admin_audit', 'd1_migrations']) {
    db.prepare('SELECT COUNT(*) FROM ' + table).get();
  }
  console.log('PASS D1 export restored to an isolated SQLite database; integrity and production policy verified');
} finally {
  db.close();
}
