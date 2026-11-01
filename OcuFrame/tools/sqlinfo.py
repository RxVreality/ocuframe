"""List the tables of a SQLite database, or run one query against it.

usage: python sqlinfo.py <db> ["select ..."]
"""
import sqlite3
import sys

con = sqlite3.connect("file:%s?mode=ro" % sys.argv[1], uri=True)
cur = con.cursor()
if len(sys.argv) > 2:
    for row in cur.execute(sys.argv[2]):
        print(row)
else:
    for (name,) in cur.execute("select name from sqlite_master where type='table'").fetchall():
        cols = [r[1] for r in cur.execute("pragma table_info('%s')" % name)]
        count = cur.execute("select count(*) from '%s'" % name).fetchone()[0]
        print("%s (%d rows): %s" % (name, count, ", ".join(cols)))
