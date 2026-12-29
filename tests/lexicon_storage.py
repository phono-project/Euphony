"""Verify migration and rollback against a closed, isolated SDK-created database."""
from contextlib import closing
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile


def run(mode):
    subprocess.run([sys.argv[1], mode], env=env, check=True, timeout=90)


with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
    root = Path(directory) / '用户 词库'
    root.mkdir()
    env = dict(os.environ, EUPHONY_TEST_PROFILE=str(root))
    path = root / 'user.sqlite3'
    legacy = root / 'learning.json'
    original = json.dumps({"schema_version": "1.0", "selections": {"ni'hao\t你好": 91, "bad-key": 2, "x\tX": -1}})
    legacy.write_text('{broken', encoding='utf-8')
    run('--broken')
    assert not path.exists() and legacy.read_text(encoding='utf-8') == '{broken'
    legacy.write_text(original, encoding='utf-8')
    run('--seed')
    assert path.is_file()
    with closing(sqlite3.connect(path)) as db:
        db.executescript("""
            CREATE TRIGGER reject_delete BEFORE DELETE ON entry
            BEGIN SELECT RAISE(ABORT,'simulated storage failure'); END;
        """)
    run('--rollback')
    with closing(sqlite3.connect(path)) as db:
        assert db.execute('SELECT frequency FROM entry').fetchall() == [(91,)]
    run('--confirmed')
    with closing(sqlite3.connect(path)) as db:
        assert db.execute('SELECT frequency FROM entry').fetchall() == [(92,)]
        db.executescript("""
            DROP TRIGGER reject_delete;
            CREATE TRIGGER reject_update BEFORE UPDATE ON entry
            BEGIN SELECT RAISE(ABORT,'simulated storage failure'); END;
        """)
    run('--overwrite')
    run('--empty')
    with closing(sqlite3.connect(path)) as db:
        assert not db.execute('SELECT * FROM entry').fetchall()
        if env.get('PHONO_TEST_MODEL_DIR'):
            db.executescript("""
                DROP TRIGGER reject_update;
                UPDATE metadata SET encoding_id='previous-model', max_length=12;
                INSERT INTO entry(surface,reading,frequency,codes) VALUES('北京','bei jing',91,x'01');
                INSERT INTO entry(surface,reading,frequency,unsupported) VALUES('你好','ni hao',5,1);
            """)
    if env.get('PHONO_TEST_MODEL_DIR'):
        run('--migrate')
        with closing(sqlite3.connect(path)) as db:
            assert db.execute('SELECT encoding_id FROM metadata').fetchone()[0] != 'previous-model'
            assert db.execute('SELECT surface,frequency,length(codes)>1 FROM entry ORDER BY id').fetchall() == [
                ('北京', 91, 1), ('你好', 5, 1)]
    assert legacy.read_text(encoding='utf-8') == original
