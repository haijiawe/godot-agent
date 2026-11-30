# -*- coding: utf-8 -*-
"""P5 域宽度：animation / TileMap+GridMap / audio bus / material 的最小闭环。

用 ``run_engine.py --tests p5`` 起编辑器＋写档（自动打开 ``tests/fixtures/p5.tscn``，
自动补 ``--agent-write``）。四组工具的共同判据是**改完读回来**，不看工具自述：

* animation.play / seek 之后 animation.list 的 playing / current 必须变；
* tilemap.set_cell / gridmap.set_cell 之后 get_cell 必须读到新值，editor.undo
  之后必须回到旧值（这两组 undo=true）；
* audio.bus.set 之后 audio.bus.list 必须读到新音量；
* resource.material.set 必须过确认门，带票后 resource.material.get 必须读到新颜色。

用法：
    python test_p5_domains.py --host 127.0.0.1 --port 4171
    python test_p5_domains.py --self-test
"""

import argparse
import sys
from pathlib import Path

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

sys.path.insert(0, str(Path(__file__).resolve().parent))

from m3_helpers import (  # noqa: E402
    E_CONFIRM,
    E_INVALID_PARAMS,
    E_NOT_FOUND,
    Checker,
    call_tool,
)
from ws_client import PROTOCOL_VERSION, JsonRpcClient, WSClient  # noqa: E402

# 写档（--agent-write）在编辑器里可见的总数：P5 后 60。
WRITE_TOOLS = 60

P5_TOOLS = (
    "animation.list",
    "animation.play",
    "animation.seek",
    "tilemap.get_cell",
    "tilemap.set_cell",
    "gridmap.get_cell",
    "gridmap.set_cell",
    "audio.bus.list",
    "audio.bus.set",
    "resource.material.get",
    "resource.material.set",
)

MATERIAL = "res://p5_material.tres"


def _open_session(host, port):
    ws = WSClient(host, port, timeout=20.0)
    ws.connect()
    rpc = JsonRpcClient(ws, default_timeout_ms=30000)
    hello = rpc.call("agent.hello", {
        "protocol_version": PROTOCOL_VERSION,
        "client": {"name": "dsh-p5-domains", "version": "0.1.0"},
        "token": "dev",
    })
    return ws, rpc, hello


def _result(payload):
    if not isinstance(payload, dict):
        return {}
    body = payload.get("result")
    return body if isinstance(body, dict) else {}


def _group_surface(c, rpc):
    listing = rpc.call("tools.list", {})
    tools = listing.get("tools") or []
    names = [t.get("name") for t in tools]
    c.eq(len(tools), WRITE_TOOLS, "A1 写档工具总数 = 60")
    c.eq(listing.get("count"), len(tools), "A2 tools.list 的 count 与数组长度一致")
    missing = [n for n in P5_TOOLS if n not in names]
    c.eq(missing, [], "A3 P5 十一个工具全部在写档可见")

    by_name = {t.get("name"): t for t in tools}
    expected = {
        "animation.list": ("scene.read", "T1", False),
        "animation.play": ("scene.write", "T2", False),
        "animation.seek": ("scene.write", "T2", False),
        "tilemap.get_cell": ("scene.read", "T1", False),
        "tilemap.set_cell": ("scene.write", "T2", True),
        "gridmap.get_cell": ("scene.read", "T1", False),
        "gridmap.set_cell": ("scene.write", "T2", True),
        "audio.bus.list": ("engine.read", "T1", False),
        "audio.bus.set": ("scene.write", "T2", False),
        "resource.material.get": ("resource.read", "T1", False),
        "resource.material.set": ("resource.write", "T2", False),
    }
    for name, (cap, tier, undo) in expected.items():
        t = by_name.get(name) or {}
        c.eq(t.get("capability"), cap, f"A4 {name} 能力位 = {cap}")
        c.eq(t.get("tier"), tier, f"A5 {name} tier = {tier}")
        c.eq(t.get("undo"), undo, f"A6 {name} undo = {undo}")


def _find_animation(body, name):
    for item in body.get("animations") or []:
        if item.get("name") == name:
            return item
    return None


def _group_animation(c, rpc):
    ok, res = call_tool(rpc, "animation.list", {"node": "/root/Main/Player"})
    c.ok(ok, "B1 animation.list 成功", "成功", getattr(res, "message", ""))
    if not ok:
        return
    body = _result(res)
    c.eq(body.get("node"), "/root/Main/Player", "B2 回包 node 是逻辑路径")
    c.eq(body.get("current"), "", "B3 初始没有当前动画")
    c.eq(body.get("playing"), False, "B4 初始没有在播放")
    walk = _find_animation(body, "Walk")
    c.ok(walk is not None, "B5 动画列表里有夹具里的 Walk", "Walk", body.get("animations"))
    if walk:
        c.ok(abs(float(walk.get("length", 0)) - 2.0) < 0.001,
             "B6 Walk 长度 = 2.0s", 2.0, walk.get("length"))
        c.eq(walk.get("loop"), False, "B7 Walk 不是循环动画")

    ok, res = call_tool(rpc, "animation.play", {"node": "/root/Main/Player", "animation": "Nope"})
    c.eq(None if ok else res.code, E_NOT_FOUND, "B8 播放不存在的动画回 -32007")
    c.ok("Walk" in str((getattr(res, "data", None) or {}).get("available", "")),
         "B9 失败回包带可用动画名", "含 Walk",
         (getattr(res, "data", None) or {}).get("available"))

    ok, res = call_tool(rpc, "animation.play",
                        {"node": "/root/Main/Player", "animation": "Walk"}, dry_run=True)
    c.ok(ok and _result(res).get("would_play") is True,
         "B10 animation.play dry_run 回 would_play=true", True, _result(res))
    ok, res = call_tool(rpc, "animation.list", {"node": "/root/Main/Player"})
    c.eq(_result(res).get("playing"), False, "B11 dry_run 没有真的开始播放")

    ok, res = call_tool(rpc, "animation.play", {"node": "/root/Main/Player", "animation": "Walk"})
    c.ok(ok and _result(res).get("played") is True,
         "B12 真播放回 played=true", True, _result(res))
    ok, res = call_tool(rpc, "animation.list", {"node": "/root/Main/Player"})
    body = _result(res)
    c.eq(body.get("current"), "Walk", "B13 读回来 current=Walk")
    c.eq(body.get("playing"), True, "B14 读回来 playing=true")

    ok, res = call_tool(rpc, "animation.seek",
                        {"node": "/root/Main/Player", "position": 0.5}, dry_run=True)
    c.ok(ok and _result(res).get("would_seek") is True,
         "B15 animation.seek dry_run 回 would_seek=true", True, _result(res))

    ok, res = call_tool(rpc, "animation.seek",
                        {"node": "/root/Main/Player", "position": 0.5})
    body = _result(res)
    c.ok(ok and body.get("seeked") is True, "B16 真 seek 回 seeked=true", True, body)
    c.ok(abs(float(body.get("position", -1)) - 0.5) < 0.05,
         "B17 seek 后位置约 0.5s", "≈0.5", body.get("position"))

    ok, res = call_tool(rpc, "animation.seek",
                        {"node": "/root/Main/Player", "position": 99.0})
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "B18 超过动画长度回 -32602")
    c.eq((getattr(res, "data", None) or {}).get("max"), 2.0,
         "B19 错误里写明 max=动画长度")

    ok, res = call_tool(rpc, "animation.list", {"node": "/root/Main"})
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "B20 非 AnimationPlayer 节点回 -32602")
    c.eq((getattr(res, "data", None) or {}).get("expected"), "AnimationPlayer",
         "B21 错误里写明 expected=AnimationPlayer")


def _cell(body):
    return (body or {}).get("cell") or {}


def _group_tilemap(c, rpc):
    ok, res = call_tool(rpc, "tilemap.get_cell",
                        {"node": "/root/Main/Tiles", "x": 2, "y": 3})
    body = _result(res)
    c.ok(ok and _cell(body).get("empty") is True,
         "C1 初始格子为空", True, body)
    c.eq(_cell(body).get("source_id"), -1, "C2 空格 source_id=-1")

    ok, res = call_tool(rpc, "tilemap.set_cell", {
        "node": "/root/Main/Tiles", "x": 2, "y": 3,
        "source_id": 1, "atlas_x": 0, "atlas_y": 0,
    }, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_set") is True, "C3 set_cell dry_run 回 would_set=true", True, body)
    ok, res = call_tool(rpc, "tilemap.get_cell",
                        {"node": "/root/Main/Tiles", "x": 2, "y": 3})
    c.eq(_cell(_result(res)).get("source_id"), -1, "C4 dry_run 没有改场景")

    ok, res = call_tool(rpc, "tilemap.set_cell", {
        "node": "/root/Main/Tiles", "x": 2, "y": 3,
        "source_id": 1, "atlas_x": 0, "atlas_y": 0,
    })
    body = _result(res)
    c.ok(ok and body.get("changed") is True, "C5 set_cell 真写入 changed=true", True, body)
    c.eq((body.get("new_cell") or {}).get("source_id"), 1, "C6 回包 new_cell.source_id=1")
    c.ok(isinstance((res or {}).get("undo_seq"), int) and (res or {}).get("undo_seq") > 0,
         "C7 回包 undo_seq > 0", ">0", (res or {}).get("undo_seq"))

    ok, res = call_tool(rpc, "tilemap.get_cell",
                        {"node": "/root/Main/Tiles", "x": 2, "y": 3})
    c.eq(_cell(_result(res)).get("source_id"), 1, "C8 读回来 source_id=1")
    c.eq(_cell(_result(res)).get("atlas"), [0, 0], "C9 读回来 atlas=[0,0]")

    ok, res = call_tool(rpc, "tilemap.get_cell",
                        {"node": "/root/Main/Tiles", "x": 2, "y": 3, "layer": 1})
    c.eq(None if ok else res.code, E_INVALID_PARAMS,
         "C10 TileMapLayer 传 layer=1 回 -32602")

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok and _result(res).get("undone", 0) >= 1,
         "C11 editor.undo 撤掉 tilemap 写入", "undone>=1", _result(res))
    ok, res = call_tool(rpc, "tilemap.get_cell",
                        {"node": "/root/Main/Tiles", "x": 2, "y": 3})
    c.eq(_cell(_result(res)).get("empty"), True, "C12 撤销后格子回到空")

    ok, res = call_tool(rpc, "tilemap.get_cell",
                        {"node": "/root/Main", "x": 0, "y": 0})
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "C13 非 TileMap 节点回 -32602")


def _group_gridmap(c, rpc):
    ok, res = call_tool(rpc, "gridmap.get_cell",
                        {"node": "/root/Main/Grid", "x": 1, "y": 2, "z": 0})
    body = _result(res)
    c.ok(ok and _cell(body).get("empty") is True, "D1 初始格子为空", True, body)
    c.eq(body.get("position"), [1, 2, 0], "D2 回包 position=[1,2,0]")

    ok, res = call_tool(rpc, "gridmap.set_cell", {
        "node": "/root/Main/Grid", "x": 1, "y": 2, "z": 0,
        "item": 3, "orientation": 4,
    }, dry_run=True)
    c.ok(ok and _result(res).get("would_set") is True,
         "D3 set_cell dry_run 回 would_set=true", True, _result(res))

    ok, res = call_tool(rpc, "gridmap.set_cell", {
        "node": "/root/Main/Grid", "x": 1, "y": 2, "z": 0,
        "item": 3, "orientation": 4,
    })
    body = _result(res)
    c.ok(ok and body.get("changed") is True, "D4 真写入 changed=true", True, body)
    c.eq(body.get("new_item"), 3, "D5 回包 new_item=3")
    c.eq(body.get("orientation"), 4, "D6 回包 orientation=4")

    ok, res = call_tool(rpc, "gridmap.get_cell",
                        {"node": "/root/Main/Grid", "x": 1, "y": 2, "z": 0})
    cell = _cell(_result(res))
    c.eq(cell.get("item"), 3, "D7 读回来 item=3")
    c.eq(cell.get("orientation"), 4, "D8 读回来 orientation=4")

    ok, res = call_tool(rpc, "gridmap.set_cell", {
        "node": "/root/Main/Grid", "x": 1, "y": 2, "z": 0,
        "item": 0, "orientation": 99,
    })
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "D9 orientation=99 回 -32602")
    c.eq((getattr(res, "data", None) or {}).get("param"), "orientation",
         "D10 错误里写明 param=orientation（参数层先于工具拦下）")

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok and _result(res).get("undone", 0) >= 1,
         "D11 editor.undo 撤掉 gridmap 写入", "undone>=1", _result(res))
    ok, res = call_tool(rpc, "gridmap.get_cell",
                        {"node": "/root/Main/Grid", "x": 1, "y": 2, "z": 0})
    c.eq(_cell(_result(res)).get("empty"), True, "D12 撤销后格子回到空")


def _group_audio(c, rpc):
    ok, res = call_tool(rpc, "audio.bus.list", {})
    body = _result(res)
    c.ok(ok, "E1 audio.bus.list 成功", "成功", getattr(res, "message", ""))
    buses = body.get("buses") or []
    c.ok(len(buses) >= 1, "E2 至少有一条总线", ">=1", len(buses))
    c.eq(body.get("count"), len(buses), "E3 count 与 buses 长度一致")
    if not buses:
        return
    target = next((b for b in buses if b.get("name") == "Master"), buses[0])
    name = target.get("name")
    old_volume = target.get("volume_db")
    old_mute = target.get("mute")
    c.ok(isinstance(name, str) and bool(name), "E4 总线名非空", "非空", name)

    ok, res = call_tool(rpc, "audio.bus.set",
                        {"bus": name, "volume_db": -12.5}, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_set") is True, "E5 dry_run 回 would_set=true", True, body)
    ok, res = call_tool(rpc, "audio.bus.list", {})
    now = next((b for b in (_result(res).get("buses") or []) if b.get("name") == name), {})
    c.eq(now.get("volume_db"), old_volume, "E6 dry_run 没有改总线音量")

    ok, res = call_tool(rpc, "audio.bus.set", {"bus": name, "volume_db": -12.5})
    body = _result(res)
    c.ok(ok and body.get("changed") is True, "E7 真写入 changed=true", True, body)
    c.ok(abs(float(body.get("new_volume_db", 0)) + 12.5) < 0.01,
         "E8 回包 new_volume_db=-12.5", -12.5, body.get("new_volume_db"))
    ok, res = call_tool(rpc, "audio.bus.list", {})
    now = next((b for b in (_result(res).get("buses") or []) if b.get("name") == name), {})
    c.ok(abs(float(now.get("volume_db", 0)) + 12.5) < 0.01,
         "E9 读回来音量真的变了", -12.5, now.get("volume_db"))

    ok, res = call_tool(rpc, "audio.bus.set", {"bus": "NoSuchBus", "volume_db": 0})
    c.eq(None if ok else res.code, E_NOT_FOUND, "E10 不存在的总线回 -32007")
    ok, res = call_tool(rpc, "audio.bus.set", {"bus": name})
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "E11 一个参数都不给回 -32602")

    # 恢复原值：同一进程后面的组不该听到测试改过的音量。
    call_tool(rpc, "audio.bus.set", {"bus": name, "volume_db": old_volume, "mute": old_mute})


def _group_material(c, rpc):
    ok, res = call_tool(rpc, "resource.material.get", {"path": MATERIAL})
    body = _result(res)
    c.ok(ok, "F1 material.get 成功", "成功", getattr(res, "message", ""))
    c.eq(body.get("class"), "StandardMaterial3D", "F2 class 正确")
    color = (body.get("properties") or {}).get("albedo_color")
    c.ok(isinstance(color, str) and color.lower().startswith("#ff0000"),
         "F3 初始 albedo_color 是红色", "#ff0000...", color)
    c.eq(body.get("truncated"), False, "F4 少量属性不置 truncated")

    ok, res = call_tool(rpc, "resource.material.get", {
        "path": MATERIAL, "property": "no_such_p5_prop"})
    c.eq(_result(res).get("missing_properties"), ["no_such_p5_prop"],
         "F5 不存在的属性进 missing_properties")

    ok, res = call_tool(rpc, "resource.material.set", {
        "path": MATERIAL, "property": "albedo_color", "value": "#00ff00",
        "value_type": "string",
    }, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_set") is True, "F6 set dry_run 回 would_set=true", True, body)
    ok, res = call_tool(rpc, "resource.material.get", {
        "path": MATERIAL, "property": "albedo_color"})
    c.ok(str((_result(res).get("properties") or {}).get("albedo_color", "")).lower().startswith("#ff0000"),
         "F7 dry_run 没有改资源")

    ok, res = call_tool(rpc, "resource.material.set", {
        "path": MATERIAL, "property": "albedo_color", "value": "#00ff00",
        "value_type": "string",
    })
    c.eq(None if ok else res.code, E_CONFIRM, "F8 不带票写材质回 -32012")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    c.ok(bool(token), "F9 回包带 confirm_token", "非空", token)
    if token:
        ok, res = call_tool(rpc, "resource.material.set", {
            "path": MATERIAL, "property": "albedo_color", "value": "#00ff00",
            "value_type": "string",
        }, confirm=token)
        body = _result(res)
        c.ok(ok and body.get("changed") is True, "F10 带票写入成功", True, body)
        c.ok(str(body.get("new_value", "")).lower().startswith("#00ff00"),
             "F11 new_value 是改后的绿色", "#00ff00...", body.get("new_value"))

    ok, res = call_tool(rpc, "resource.material.get", {
        "path": MATERIAL, "property": "albedo_color"})
    color = (_result(res).get("properties") or {}).get("albedo_color")
    c.ok(isinstance(color, str) and color.lower().startswith("#00ff00"),
         "F12 读回来颜色真的变绿", "#00ff00...", color)

    ok, res = call_tool(rpc, "resource.material.get", {"path": "res://main.tscn"})
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "F13 非材质资源回 -32602")
    c.eq((getattr(res, "data", None) or {}).get("expected"), "Material",
         "F14 错误里写明 expected=Material")

    ok, res = call_tool(rpc, "resource.material.set", {
        "path": MATERIAL, "property": "no_such_p5_prop", "value": "1"}, dry_run=True)
    c.eq(None if ok else res.code, E_NOT_FOUND, "F15 未知材质属性回 -32007")


GROUPS = [
    ("A 工具面", _group_surface),
    ("B animation", _group_animation),
    ("C tilemap", _group_tilemap),
    ("D gridmap", _group_gridmap),
    ("E audio", _group_audio),
    ("F material", _group_material),
]


def run_against_engine(host, port):
    c = Checker("P5 域宽度", real=True)
    try:
        ws, rpc, hello = _open_session(host, port)
    except Exception as e:  # noqa: BLE001
        c.ok(False, "连接并完成 agent.hello", "握手成功",
             f"{type(e).__name__}: {e}")
        return c.summary()

    try:
        c.eq(hello.get("mode"), "editor", "P0 连的是编辑器进程")
        for title, fn in GROUPS:
            print(f"\n-- {title} --")
            try:
                fn(c, rpc)
            except Exception as e:  # noqa: BLE001
                c.ok(False, f"{title}：未抛异常", "正常返回",
                     f"{type(e).__name__}: {e}")
    finally:
        try:
            ws.close()
        except Exception:  # noqa: BLE001
            pass
    return c.summary()


def run_self_test():
    c = Checker("P5 域宽度自检", real=False)
    c.eq(len(P5_TOOLS), 11, "P5 工具名有 11 个")
    c.eq(len(set(P5_TOOLS)), 11, "P5 工具名无重复")
    c.ok(WRITE_TOOLS == 60, "写档工具数常量是 60", 60, WRITE_TOOLS)
    c.ok(MATERIAL.startswith("res://") and MATERIAL.endswith(".tres"),
         "材质夹具是 res:// 下的 .tres", "res://*.tres", MATERIAL)
    return c.summary()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4171)
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()
    if args.self_test:
        return run_self_test()
    return run_against_engine(args.host, args.port)


if __name__ == "__main__":
    raise SystemExit(main())
