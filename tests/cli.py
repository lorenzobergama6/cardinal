"""Always run offline contract tests. Set CARDINAL_TEST_SQLITE_DRIVER for SQLite."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

exe = str(Path(sys.argv[1]).resolve())
tmp = tempfile.TemporaryDirectory()
root = Path(tmp.name)
env = dict(os.environ, CARDINAL_HOME=str(root))
env.pop("CARDINAL_CONNECTION_STRING", None)
env.pop("CARDINAL_CONNECTION", None)


def run(*args, rc=0, data="", raw=False, cwd=None):
    p = subprocess.run([exe, *args], input=data, capture_output=True,
                       encoding="utf-8", env=env, timeout=15, cwd=cwd)
    assert p.returncode == rc, (args, p.returncode, p.stdout, p.stderr)
    return p.stdout if raw else json.loads(p.stdout)


caps = run("capabilities")
assert caps["protocol_version"] == 1
assert "skill" in caps["commands"] and "skill" not in caps["serve_ops"]
assert caps["metadata"] == [
    "catalogs", "column-privileges", "columns", "describe", "foreign-keys", "indexes", "keys",
    "privileges", "procedure-params", "procedures", "references", "schemas", "tables", "types",
]
assert caps["requires_table"] == [
    "column-privileges", "columns", "ddl", "describe", "foreign-keys", "import",
    "indexes", "keys", "privileges", "procedure-params", "references",
]
assert {"native-sql", "isolation"} <= set(caps["serve_ops"])
project = root / "skill-project"
project.mkdir()
expected_skill = (Path(__file__).resolve().parents[1] / "skills/cardinal/SKILL.md").read_text(
    encoding="utf-8")
skill_path = project / ".agents/skills/cardinal/SKILL.md"
receipt = run("skill", cwd=project)
assert receipt["ok"] and project / receipt["output"] == skill_path
assert skill_path.read_text(encoding="utf-8") == expected_skill
skill_path.write_text("outdated skill", encoding="utf-8")
assert run("skill", cwd=project)["ok"]
assert skill_path.read_text(encoding="utf-8") == expected_skill
custom_skill = project / ".claude/skills/cardinal/SKILL.md"
assert run("skill", "-o", str(custom_skill), cwd=project)["ok"]
assert custom_skill.read_text(encoding="utf-8") == expected_skill
assert run("skill", "--sql", "select 1", cwd=project, rc=1)["error"]["code"] == "usage"
assert run("skill", "-o", str(skill_path / "SKILL.md"), cwd=project, rc=5)["error"]["code"] == "io"
assert skill_path.read_text(encoding="utf-8") == expected_skill
dsns = run("dsns")
assert [c["name"] for c in dsns["columns"]] == ["name", "description"]
assert dsns["row_count"] == len(dsns["rows"]) and all(len(row) == 2 for row in dsns["rows"])
assert run("version")["ok"]
name = 'café "α" 😀'
run("connections", "add", name, "-s", "DSN=sample")
assert json.loads((root / "connections.json").read_text(encoding="utf-8"))[0]["name"] == name
run("connections", "remove", name)
assert run("query", "select ?", "--params", "[1,]", rc=1)["error"]["code"] == "usage"
assert not run("query", "--nonsense", rc=1)["ok"]
assert not run("query", "--max-rows", "-3", rc=1)["ok"]
assert not run("query", "--timeout", rc=1)["ok"]
assert not run("connections", "remove", "missing", rc=1)["ok"]
run("connections", "add", "local", "-s", "DSN=sample")
assert run("connections", "list")["rows"] == [["local", "***"]]
run("connections", "remove", "local")
assert not run("connections")["rows"]
for key in ("Pwd", "PASSWORD", "Access Token", "client_secret", "ApiKey"):
    result = run("connections", "add", "unsafe", "-s", f"DSN={{a;b}};{key}={{fixture;value}}", rc=1)
    assert "fixture" not in json.dumps(result)
assert not run("connections")["rows"]
env["CARDINAL_DB_TEST"] = "DSN=sample;PWD=fixture"
run("connections", "add", "ref", "-s", "env:CARDINAL_DB_TEST")
assert "fixture" not in (root / "connections.json").read_text(encoding="utf-8")
del env["CARDINAL_DB_TEST"]
assert run("connections", "list")["rows"] == [["ref", "***"]]
assert run("test", "-c", "ref", rc=1)["error"]["code"] == "usage"
run("connections", "add", "bad", "-s", "env:CARDINAL_DB_TEST;PWD=x", rc=1)
run("connections", "remove", "ref")
(root / "drivers.json").write_text('[{"name":"unavailable","template":"","library":{},"downloads":{}}]')
assert run("install-driver", "unavailable", rc=4)["error"]["code"] == "driver"
for marker in (",", '"', "\r", "\n"):
    assert run("export", "select 1", "--null", marker, "-o", str(root / "bad.csv"), rc=1)["error"]["code"] == "usage"
    assert run("import", "t", "-f", "unused.csv", "--null", marker, rc=1)["error"]["code"] == "usage"
driver = os.getenv("CARDINAL_TEST_SQLITE_DRIVER")
if not driver:
    print("Offline tests passed. SQLite integration not requested.")
    sys.exit(0)

(root / "connections.json").write_text(json.dumps([
    {"name": "saved", "driver": driver, "connection_string": "Database=:memory:"}
]))
assert run("query", "select 42", "-c", "saved")["rows"] == [[42]]
env["CARDINAL_CONNECTION_STRING"] = f"Driver={{{driver}}};Database=:memory:"
env["CARDINAL_DB_TEST"] = env["CARDINAL_CONNECTION_STRING"]
run("connections", "add", "ref", "-s", "env:CARDINAL_DB_TEST")
assert run("query", "select 42", "-c", "ref")["rows"] == [[42]]
assert run("test")["rows"][0][0].lower().startswith("sqlite")
info = run("info")
assert [c["name"] for c in info["columns"]] == ["property", "value"]
properties = dict(info["rows"])
assert properties["dbms"].lower().startswith("sqlite")
assert properties["async_mode"] in ("statement", "connection", "none")
assert properties["foreign_keys"] in ("true", "false", None)
assert run("types", "--max-rows", "1")["row_count"] == 1
assert run("query", "select 1", "--isolation", "invalid", rc=1)["error"]["code"] == "usage"
for size in ("0", "1001"):
    bad = run("export", "select 1", "-o", str(root / "bad.csv"), "--fetch-size", size, rc=1)
    assert bad["error"]["code"] == "usage"
    assert run("import", "t", "-f", "unused.csv", "--batch-size", size, rc=1)["error"]["code"] == "usage"
for option in ("--fetch-size", "--batch-size"):
    assert run("query", "select 1", option, "2", rc=1)["error"]["code"] == "usage"
assert run("query", "select 1", "--read-only")["rows"] == [[1]]
assert run("query", "create table t(a)", "--read-only", rc=3)["error"]["code"] == "read_only"
values = [9007199254740993, "café 😀", None, "", "z"*10001]
r = run("query", "select ?,?,?,?,?", "--params", json.dumps(values))
assert r["rows"][0] == [str(values[0]), *values[1:]]
assert run("query","select ?","--params",'[{"type":"bigint","value":"9223372036854775807"}]')["rows"] == [["9223372036854775807"]]
assert run("query", "select x'00ff'")["rows"] == [["00ff"]]
assert run("query", "select zeroblob(10001)")["rows"] == [["00"*10001]]
# Table width counts escaped Unicode code points, including the ellipsis.
def table(*cells):
    sql = "select " + ",".join("?" for _ in cells)
    return run("query", sql, "--params", json.dumps(cells, ensure_ascii=False), "--format", "table",
               "--no-header", "--max-width", "8", raw=True)


assert table("é" * 8, "é" * 9, "abcdefgh", "abcdefghi") == "éééééééé | ééééééé… | abcdefgh | abcdefg…\n"
assert table("😀" * 8, "abcdefg😀x", None, "") == "😀😀😀😀😀😀😀😀 | abcdefg… | NULL | \n"
assert table("x\ty\nz\\", "ab\rc", "a\\b") == "x\\ty\\nz… | ab\\rc | a\\\\b\n"
assert table("😀" * 10000) == "😀" * 7 + "…\n"
assert run("query", "select 1 as id, 2 as id", "--format", "jsonl") == {"id": 1, "id_2": 2}
assert run("query", "select 1 union all select 2","--max-rows","1")["truncated"]
assert run("query", "select 1","--max-rows","1")["truncated"] is False
assert run("query", data="select 123")["rows"] == [[123]]
assert run("query", "select * from absent", rc=3)["error"]["sqlstate"]
target = root / "export.csv"
run("export", "select 'a,b' as x, null as y", "--null", "NULL", "-o", str(target))
assert target.read_text()=='x,y\n"a,b",NULL\n'
run("export", "select * from absent", "-o", str(target), rc=3)
assert target.read_text()=='x,y\n"a,b",NULL\n'
run("export", "select 1", "-o", str(root/"missing"/"x"),rc=5)
# Rowsets must preserve NULLs, a short final fetch and limits that split a block.
numbers = "select 1 as n union all select null union all select 3 union all select 4 union all select 5"
for limit in (0, 3, 5):
    receipt = run("export", numbers, "--fetch-size", "2", "--max-rows", str(limit),
                  "--null", "NA", "-o", str(target))
    assert receipt["row_count"] == (limit or 5) and receipt["truncated"] == (limit == 3)
    assert target.read_text() == ("n\n1\nNA\n3\n" if limit == 3 else "n\n1\nNA\n3\n4\n5\n")
# Long fields and binary data must survive any scalar fallback.
run("export", "select zeroblob(10001) as b, ? as t", "--params", json.dumps(["z" * 10001]),
    "--fetch-size", "2", "-o", str(target))
assert target.read_text() == "b,t\n" + "00" * 10001 + "," + "z" * 10001 + "\n"
requests = [
    {"op":"script","sql":"create table t(x integer primary key);insert into t values(3)"},
    {"op":"begin"},{"sql":"insert into t values(?)","params":[4]},
    {"op":"rollback"},{"sql":"select * from t"},
    {"op":"script","atomic":True,"sql":"insert into t values(7);select * from missing"},
    {"sql":"select * from t"},{"op":"columns","table":"t"},
    {"op":"keys","table":"t"},
    {"op":"open","max_rows":1,"sql":"select 1 union all select 2 union all select 3"},
    {"op":"fetch","max_rows":1},{"op":"fetch","max_rows":1},
    {"op":"fetch"},{"op":"begin"},{"sql":"insert into t values(5)"},{"op":"commit"},
    {"sql":"select count(*) from t"},{"op":"ping"},{"op":"quit"}
]
data = "bad json\n" + "".join(json.dumps(dict(j, id=i))+"\n" for i,j in enumerate(requests))
ready, bad, *replies = map(json.loads, run("serve", data=data, raw=True).splitlines())
assert ready["event"] == "ready" and not bad["ok"]
assert bad["error"]["message"].startswith("Invalid JSON at byte")
assert [r["id"] for r in replies] == list(range(len(requests)))
assert replies[0]["results"][1]["affected_rows"] == 1
assert replies[1]["transaction"] and not replies[3]["transaction"]
assert replies[4]["rows"] == replies[6]["rows"] == [[3]]
assert replies[5]["error"]["statement_index"] == 2
assert replies[7]["row_count"] == replies[8]["row_count"] == 1
assert [r["has_more"] for r in replies[9:12]] == [True,True,False]
assert [r["rows"] for r in replies[9:12]] == [[[1]],[[2]],[[3]]]
assert not replies[12]["ok"] and replies[16]["rows"] == [[2]]
assert replies[17]["message"] == "pong"
# Drivers may reject optional catalog calls. The session must survive either outcome.
catalog = {"references": "FKTABLE_NAME", "privileges": "PRIVILEGE",
           "column-privileges": "COLUMN_NAME", "procedure-params": "COLUMN_NAME"}
requests = [
    {"op": "script", "sql": "create table p(id integer primary key); create table c(x references p(id))"},
    *({"op": op, "table": "p"} for op in catalog),
    {"op": "native-sql", "sql": "create table translated(x)"},
    {"sql": "select count(*) from sqlite_master where name='translated'"},
    {"op": "isolation", "level": "invalid"}, {"op": "begin"},
    {"op": "isolation", "level": "serializable"}, {"op": "rollback"}, {"op": "info"}
]
data = "".join(json.dumps(j) + "\n" for j in requests)
_, setup, *metadata, translated, check, invalid, begin, blocked, rollback, info = map(
    json.loads, run("serve", data=data, raw=True).splitlines())
assert setup["ok"] and len(metadata) == len(catalog)
for (op, column), result in zip(catalog.items(), metadata):
    if not result["ok"]:
        assert result["error"]["code"] == "query_failed"
        continue
    names = [c["name"].upper() for c in result["columns"]]
    assert column in names
    if op == "references" and result["rows"]:
        assert result["rows"][0][names.index(column)] == "c"
if translated["ok"]:
    assert "translated" in translated["rows"][0][0].lower()
else:
    assert translated["error"]["code"] == "query_failed"
assert check["rows"] == [[0]] and invalid["error"]["code"] == "usage"
assert begin["transaction"] and blocked["transaction"] and blocked["error"]["code"] == "query_failed"
assert rollback["ok"] and not rollback["transaction"] and dict(info["rows"])["dbms"] == properties["dbms"]
# An invalid seek must leave the prefetched next row on a forward-only cursor intact.
opened = {"op": "open", "sql": numbers, "max_rows": 1}
fetch = {"op": "fetch", "max_rows": 1}
requests = [opened, dict(fetch, row=0), dict(fetch, row=3), fetch, {"op": "close_cursor"},
            dict(opened, scrollable=True), dict(fetch, row=3), fetch, dict(fetch, row=1),
            dict(fetch, row=5), fetch, {"sql": "select 42"}]
data = "".join(json.dumps(j) + "\n" for j in requests)
_, first, zero, seek, second, closed, scroll, third, fourth, back, last, exhausted, query = map(
    json.loads, run("serve", data=data, raw=True).splitlines())
assert first["rows"] == [[1]] and zero["error"]["code"] == "usage" and not seek["ok"]
assert second["rows"] == [[None]] and closed["ok"]
if scroll["ok"]:
    assert scroll["rows"] == back["rows"] == [[1]]
    assert third["rows"] == [[3]] and fourth["rows"] == [[4]]
    assert last["rows"] == [[5]] and not last["has_more"]
else:
    assert scroll["error"]["code"] == "query_failed"
assert not exhausted["ok"] and query["rows"] == [[42]]
# UTF-16 escapes, request IDs and malformed lines must survive a persistent session.
probe = ['{"op":"ping","id":"\\ud83d\\ude00"}', '{"op":"ping","id":"\\ud800"}',
         '{"id":18446744073709551615,"sql":"SELECT 1"}', '{"op":"quit"}']
_, smile, invalid, large, bye = map(json.loads, run("serve", data="\n".join(probe)+"\n", raw=True).splitlines())
assert smile["id"] == "😀" and invalid["error"]["code"] == "usage"
assert large["id"] == 2**64 - 1 and large["rows"] == [[1]] and bye["ok"]
assert run("query", "select ?", "--params", '[{"type":"text","value":"hello"}]')["rows"] == [["hello"]]
for hint, value in (("bigint", "1x"), ("decimal", "1.2.3"), ("text", 7)):
    params = json.dumps([{"type": hint, "value": value}])
    assert run("query", "select ?", "--params", params, rc=1)["error"]["code"] == "usage"
print("SQLite ODBC and CLI contract checks passed")
env["CARDINAL_CONNECTION_STRING"] = f"Driver={{{driver}}};Database={root / 'scratch.db'}"
run("query","create table test_import (a integer primary key,b text)")
csv = root / "data.csv"
csv.write_text('a,b\n1,"first, row"\n2,"two\nlines"\n3,NULL\n')
assert run("import","test_import","-f",str(csv),"--null","NULL")["affected_rows"]==3
assert run("query","select * from test_import order by a")["rows"] == [[1,"first, row"],[2,"two\nlines"],[3,None]]
assert run("ddl","test_import")["rows"][0][0].lower().startswith("create table")
assert run("explain","select * from test_import")["row_count"]>0
csv.write_text('a,b\n4,ok\n5\n')
run("import","test_import","-f",str(csv),rc=1)
assert run("query","select count(*) from test_import")["rows"]==[[3]]
batch = ("import", "test_import", "-f", str(csv), "--batch-size", "2", "--null", "NULL")
csv.write_text("a,b\n")
assert run(*batch)["affected_rows"] == 0
csv.write_text("a,b\n4,x\n5,NULL\n6,café 😀\n7,\"NULL\"\n8,\n", encoding="utf-8")
assert run(*batch)["affected_rows"] == 5
assert run("query", "select * from test_import where a > 3 order by a")["rows"] == [
    [4, "x"], [5, None], [6, "café 😀"], [7, "NULL"], [8, ""]]
# A duplicate key in the second batch must also roll back the completed first batch.
csv.write_text("a,b\n9,a\n10,b\n11,c\n4,duplicate\n")
assert run(*batch, rc=3)["error"]["code"] == "query_failed"
assert run("query", "select count(*) from test_import")["rows"] == [[8]]
run("query", "create table roundtrip (a integer, b text)")
values = [[1, None], [2, "NULL"], [3, ""], [4, 'a,"b"\nc']]
for marker in ("NULL", ""):
    run("export", """select 1 as a, null as b union all select 2, 'NULL'
                     union all select 3, '' union all select 4, 'a,"b"\nc'""",
        "--null", marker, "-o", str(csv))
    run("import", "roundtrip", "-f", str(csv), "--null", marker)
    assert run("query", "select * from roundtrip order by a")["rows"] == values
    run("query", "delete from roundtrip")
p = subprocess.Popen([exe,"serve"],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True,env=env)
try:
    assert json.loads(p.stdout.readline())["event"] == "ready"
    for j in ({"op":"ping","id":9},{"op":"cancel","id":10},{"op":"quit","id":11}):
        print(json.dumps(j),file=p.stdin,flush=True)
        reply=json.loads(p.stdout.readline())
        assert reply["id"]==j["id"] and reply["ok"]
    assert p.wait(timeout=5)==0
finally:
    if p.poll() is None:
        p.kill()

# Check the example as a real agent connecting to the built executable.
example = Path(__file__).resolve().parents[1] / "examples" / "agent.py"
pages = subprocess.check_output([sys.executable, str(example), exe], env=env, timeout=15, text=True)
assert [json.loads(p)["rows"] for p in pages.splitlines()] == [[[1]], [[2]]]
print("CSV, DDL, plan, interactive protocol and agent example passed")
