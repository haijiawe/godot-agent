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
import uuid
from pathlib import Path

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

sys.path.insert(0, str(Path(__file__).resolve().parent))

from m3_helpers import (  # noqa: E402
    E_CONFIRM,
    E_CONFLICT,
    E_INVALID_PARAMS,
    E_NOT_FOUND,
    E_PRECONDITION,
    E_STALE_HANDLE,
    Checker,
    _describe,
    call_tool,
)
from ws_client import PROTOCOL_VERSION, JsonRpcClient, WSClient  # noqa: E402

# 写档（--agent-write）在编辑器里可见的总数：P14 后 96（P13 的 90 + 场景扩展 6）。
WRITE_TOOLS = 96

P5_TOOLS = (
    "animation.list",
    "animation.play",
    "animation.seek",
    "animation.stop",
    "animation.queue",
    "animation.blend",
    "tilemap.get_cell",
    "tilemap.set_cell",
    "tilemap.paint",
    "gridmap.get_cell",
    "gridmap.set_cell",
    "gridmap.paint",
    "audio.bus.list",
    "audio.bus.set",
    "audio.bus.create",
    "audio.bus.delete",
    "audio.effect.add",
    "audio.effect.remove",
    "audio.effect.set",
    "resource.material.get",
    "resource.material.set",
    "resource.material.texture",
    "resource.load",
    "resource.save",
    "resource.create",
    "resource.release",
)

MATERIAL = "res://p5_material.tres"
TEXTURE = "res://p5_texture.tres"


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
    c.eq(len(tools), WRITE_TOOLS, "A1 写档工具总数 = 90")
    c.eq(listing.get("count"), len(tools), "A2 tools.list 的 count 与数组长度一致")
    missing = [n for n in P5_TOOLS if n not in names]
    c.eq(missing, [], "A3 P5 二十六个工具全部在写档可见")

    by_name = {t.get("name"): t for t in tools}
    expected = {
        "animation.list": ("scene.read", "T1", False),
        "animation.play": ("scene.write", "T2", True),
        "animation.seek": ("scene.write", "T2", True),
        "animation.stop": ("scene.write", "T2", True),
        "animation.queue": ("scene.write", "T2", True),
        "animation.blend": ("scene.write", "T2", True),
        "tilemap.get_cell": ("scene.read", "T1", False),
        "tilemap.set_cell": ("scene.write", "T2", True),
        "tilemap.paint": ("scene.write", "T2", True),
        "gridmap.get_cell": ("scene.read", "T1", False),
        "gridmap.set_cell": ("scene.write", "T2", True),
        "gridmap.paint": ("scene.write", "T2", True),
        "audio.bus.list": ("engine.read", "T1", False),
        "audio.bus.set": ("scene.write", "T2", False),
        "audio.bus.create": ("scene.write", "T2", False),
        "audio.bus.delete": ("scene.write", "T2", False),
        "audio.effect.add": ("scene.write", "T2", False),
        "audio.effect.remove": ("scene.write", "T2", False),
        "audio.effect.set": ("scene.write", "T2", False),
        "resource.material.get": ("resource.read", "T1", False),
        "resource.material.set": ("resource.write", "T2", False),
        "resource.material.texture": ("resource.write", "T2", False),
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

    ok, res = call_tool(rpc, "animation.list", {"node": "/root/Main/Player"})
    body = _result(res)
    c.eq(body.get("queue"), [], "B20 初始播放队列为空")
    c.eq(body.get("default_blend_time"), 0.0, "B21 初始默认混合时间为 0")

    ok, res = call_tool(rpc, "animation.queue",
                        {"node": "/root/Main/Player", "animation": "Walk"}, dry_run=True)
    c.ok(ok and _result(res).get("would_queue") is True,
         "B22 queue dry_run 回 would_queue=true", True, _result(res))
    ok, res = call_tool(rpc, "animation.list", {"node": "/root/Main/Player"})
    c.eq(_result(res).get("queue"), [], "B23 dry_run 没有改播放队列")

    ok, res = call_tool(rpc, "animation.queue",
                        {"node": "/root/Main/Player", "animation": "Walk"})
    body = _result(res)
    c.ok(ok and body.get("queued") == 1, "B24 真入队回 queued=1", 1, body)
    c.eq(body.get("queue"), ["Walk"], "B25 回包队列里有 Walk")
    ok, res = call_tool(rpc, "animation.queue",
                        {"node": "/root/Main/Player", "clear": True})
    c.eq(_result(res).get("queue"), [], "B26 clear=true 清空队列")

    ok, res = call_tool(rpc, "animation.blend",
                        {"node": "/root/Main/Player", "time": 0.25}, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_set") is True, "B27 blend dry_run 回 would_set=true", True, body)
    ok, res = call_tool(rpc, "animation.blend",
                        {"node": "/root/Main/Player", "time": 0.25})
    body = _result(res)
    c.ok(ok and abs(float(body.get("new_time", -1)) - 0.25) < 0.001,
         "B28 默认混合时间读回 0.25", 0.25, body.get("new_time"))
    ok, res = call_tool(rpc, "animation.blend",
                        {"node": "/root/Main/Player", "time": 0.1, "from": "Walk"})
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "B29 from/to 只给一个回 -32602")
    c.eq((getattr(res, "data", None) or {}).get("param"), "to",
         "B30 错误里写明缺的是 to")

    ok, res = call_tool(rpc, "animation.stop",
                        {"node": "/root/Main/Player"}, dry_run=True)
    c.ok(ok and _result(res).get("would_stop") is True,
         "B31 stop dry_run 回 would_stop=true", True, _result(res))
    ok, res = call_tool(rpc, "animation.stop", {"node": "/root/Main/Player"})
    body = _result(res)
    c.ok(ok and body.get("stopped") is True, "B32 真 stop 回 stopped=true", True, body)
    c.eq(body.get("playing"), False, "B33 stop 后 playing=false")

    # 播放状态撤销：P9 起 play/seek/stop/queue/blend 都进 UndoRedo。
    ok, res = call_tool(rpc, "animation.play", {"node": "/root/Main/Player", "animation": "Walk"})
    c.ok(ok and isinstance(_result(res).get("undo_seq"), int) and _result(res).get("undo_seq") > 0,
         "B36 play 回包 undo_seq > 0", ">0", _result(res).get("undo_seq"))
    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok, "B37 editor.undo 撤掉 play", True, getattr(res, "message", ""))
    ok, res = call_tool(rpc, "animation.list", {"node": "/root/Main/Player"})
    c.eq(_result(res).get("playing"), False, "B38 撤销 play 后 playing=false")

    ok, res = call_tool(rpc, "animation.blend", {"node": "/root/Main/Player", "time": 0.33})
    c.ok(ok and _result(res).get("undo_seq", 0) > 0,
         "B39 blend 回包 undo_seq > 0", ">0", _result(res).get("undo_seq"))
    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok, "B40 editor.undo 撤掉 blend", True, getattr(res, "message", ""))
    ok, res = call_tool(rpc, "animation.list", {"node": "/root/Main/Player"})
    c.eq(_result(res).get("default_blend_time"), 0.25, "B41 撤销后默认混合时间回 0.25")

    ok, res = call_tool(rpc, "animation.queue", {"node": "/root/Main/Player", "animation": "Walk"})
    c.ok(ok and _result(res).get("undo_seq", 0) > 0,
         "B42 queue 回包 undo_seq > 0", ">0", _result(res).get("undo_seq"))
    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok, "B43 editor.undo 撤掉 queue", True, getattr(res, "message", ""))
    ok, res = call_tool(rpc, "animation.list", {"node": "/root/Main/Player"})
    c.eq(_result(res).get("queue"), [], "B44 撤销后播放队列为空")

    ok, res = call_tool(rpc, "animation.play", {"node": "/root/Main/Player", "animation": "Walk"})
    c.ok(ok, "B45 再次播放 Walk", True, getattr(res, "message", ""))
    ok, res = call_tool(rpc, "animation.stop", {"node": "/root/Main/Player"})
    c.ok(ok and _result(res).get("undo_seq", 0) > 0,
         "B46 stop 回包 undo_seq > 0", ">0", _result(res).get("undo_seq"))
    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok, "B47 editor.undo 撤掉 stop", True, getattr(res, "message", ""))
    ok, res = call_tool(rpc, "animation.list", {"node": "/root/Main/Player"})
    c.eq(_result(res).get("playing"), True, "B48 撤销 stop 后 playing 恢复 true")

    ok, res = call_tool(rpc, "animation.list", {"node": "/root/Main"})
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "B34 非 AnimationPlayer 节点回 -32602")
    c.eq((getattr(res, "data", None) or {}).get("expected"), "AnimationPlayer",
         "B35 错误里写明 expected=AnimationPlayer")


def _track0(body):
    tracks = (body or {}).get("tracks") or []
    return tracks[0] if tracks else {}


def _keys(body):
    return _track0(body).get("keys") or []


def _group_keyframes(c, rpc):
    node = "/root/Main/Player"

    ok, res = call_tool(rpc, "animation.clip.create", {
        "node": node, "name": "P9Clip", "length": 1.5, "loop": True,
    }, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_create") is True,
         "G1 clip.create dry_run 回 would_create=true", True, body)
    ok, res = call_tool(rpc, "animation.list", {"node": node})
    c.ok(_find_animation(_result(res), "P9Clip") is None,
         "G2 dry_run 没有真的建动画")

    ok, res = call_tool(rpc, "animation.clip.create", {
        "node": node, "name": "P9Clip", "length": 1.5, "loop": True,
    })
    body = _result(res)
    c.ok(ok and body.get("created") is True and body.get("created_library") is False,
         "G3 clip.create 复用默认库并回 created=true", True, body)
    ok, res = call_tool(rpc, "animation.list", {"node": node})
    clip = _find_animation(_result(res), "P9Clip")
    c.ok(clip is not None and abs(float(clip.get("length", 0)) - 1.5) < 0.001,
         "G4 读回来 P9Clip 长度 1.5", 1.5, clip and clip.get("length"))
    c.eq(clip.get("loop") if clip else None, True, "G5 读回来 loop=true")

    ok, res = call_tool(rpc, "animation.clip.create", {
        "node": node, "name": "P9Clip", "length": 1.0,
    })
    c.eq(None if ok else res.code, E_PRECONDITION, "G6 同名不覆盖回 -32011")

    ok, res = call_tool(rpc, "animation.track.add", {
        "node": node, "animation": "P9Clip", "type": "position_3d",
        "path": "Player:position", "interpolation": "linear",
    }, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_add") is True and body.get("track") == 0,
         "G7 track.add dry_run 回 track=0", 0, body)

    ok, res = call_tool(rpc, "animation.track.add", {
        "node": node, "animation": "P9Clip", "type": "position_3d",
        "path": "Player:position", "interpolation": "linear",
    })
    body = _result(res)
    c.ok(ok and body.get("added") is True and body.get("track") == 0,
         "G8 track.add 真加一条轨道", 0, body)

    ok, res = call_tool(rpc, "animation.keyframe.set", {
        "node": node, "animation": "P9Clip", "track": 0, "time": 0.0,
        "value": "0,0,0", "value_type": "vector3",
    }, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_set") is True and body.get("key_index") == 0,
         "G9 keyframe.set dry_run 回 key_index=0", 0, body)

    ok, res = call_tool(rpc, "animation.keyframe.set", {
        "node": node, "animation": "P9Clip", "track": 0, "time": 0.0,
        "value": "0,0,0", "value_type": "vector3",
    })
    body = _result(res)
    c.ok(ok and body.get("changed") is True and body.get("key_index") == 0,
         "G10 插入第 0 帧", 0, body)
    c.ok(isinstance((res or {}).get("undo_seq"), int) and (res or {}).get("undo_seq") > 0,
         "G11 keyframe.set 回包 undo_seq > 0", ">0", (res or {}).get("undo_seq"))

    ok, res = call_tool(rpc, "animation.keyframe.set", {
        "node": node, "animation": "P9Clip", "track": 0, "time": 1.0,
        "value": "1,2,3", "value_type": "vector3",
    })
    body = _result(res)
    c.ok(ok and body.get("key_index") == 1 and body.get("updated") is False,
         "G12 插入第 1 帧", 1, body)

    ok, res = call_tool(rpc, "animation.keyframe.list", {
        "node": node, "animation": "P9Clip", "track": 0})
    body = _result(res)
    c.eq(body.get("total_keys"), 2, "G13 keyframe.list 总数 = 2")
    keys = _keys(body)
    c.eq(keys[1].get("value") if len(keys) > 1 else None,
         {"x": 1.0, "y": 2.0, "z": 3.0},
         "G14 第 1 帧读回来 value={x:1,y:2,z:3}")
    c.ok(len(keys) > 1 and abs(float(keys[1].get("time", -1)) - 1.0) < 0.001,
         "G15 第 1 帧时间 = 1.0", 1.0, keys[1].get("time") if len(keys) > 1 else None)

    ok, res = call_tool(rpc, "animation.keyframe.set", {
        "node": node, "animation": "P9Clip", "track": 9, "time": 0.0, "value": "0",
    })
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "G16 轨道越界回 -32602")

    ok, res = call_tool(rpc, "animation.keyframe.remove", {
        "node": node, "animation": "P9Clip", "track": 0, "time": 0.5})
    c.eq(None if ok else res.code, E_NOT_FOUND, "G17 没有精确时间的帧回 -32007")
    c.eq((getattr(res, "data", None) or {}).get("key_times"), [0.0, 1.0],
         "G18 失败回包带 key_times 供自纠")

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok and _result(res).get("undone", 0) >= 1,
         "G19 撤销最后一次插帧", "undone>=1", _result(res))
    ok, res = call_tool(rpc, "animation.keyframe.list", {
        "node": node, "animation": "P9Clip", "track": 0})
    c.eq(_result(res).get("total_keys"), 1, "G20 撤销后只剩 1 帧")

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok and _result(res).get("undone", 0) >= 1,
         "G21 再撤销第 0 帧", "undone>=1", _result(res))
    ok, res = call_tool(rpc, "animation.keyframe.list", {
        "node": node, "animation": "P9Clip", "track": 0})
    c.eq(_result(res).get("total_keys"), 0, "G22 撤销后关键帧为空")

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok and _result(res).get("undone", 0) >= 1,
         "G23 撤销加轨道", "undone>=1", _result(res))
    ok, res = call_tool(rpc, "animation.keyframe.list", {
        "node": node, "animation": "P9Clip"})
    c.eq(_result(res).get("track_count"), 0, "G24 撤销后轨道数为 0")

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok and _result(res).get("undone", 0) >= 1,
         "G25 撤销建动画", "undone>=1", _result(res))
    ok, res = call_tool(rpc, "animation.list", {"node": node})
    c.ok(_find_animation(_result(res), "P9Clip") is None,
         "G26 撤销后 P9Clip 已不存在")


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

    batch = [
        {"x": 4, "y": 4, "source_id": 1, "atlas_x": 0, "atlas_y": 0},
        {"x": 5, "y": 4, "source_id": 1, "atlas_x": 0, "atlas_y": 0},
    ]
    ok, res = call_tool(rpc, "tilemap.paint",
                        {"node": "/root/Main/Tiles", "cells": batch}, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_paint") is True and body.get("changed_count") == 2,
         "C13 paint dry_run 回两格待改", "changed_count=2", body)
    ok, res = call_tool(rpc, "tilemap.get_cell",
                        {"node": "/root/Main/Tiles", "x": 4, "y": 4})
    c.eq(_cell(_result(res)).get("empty"), True, "C14 paint dry_run 没有改场景")

    ok, res = call_tool(rpc, "tilemap.paint",
                        {"node": "/root/Main/Tiles", "cells": batch})
    body = _result(res)
    c.ok(ok and body.get("changed_count") == 2 and body.get("changed") is True,
         "C15 paint 真写入两格", "changed_count=2", body)
    c.ok(isinstance((res or {}).get("undo_seq"), int) and (res or {}).get("undo_seq") > 0,
         "C16 paint 回包 undo_seq > 0", ">0", (res or {}).get("undo_seq"))
    ok, res = call_tool(rpc, "tilemap.get_cell",
                        {"node": "/root/Main/Tiles", "x": 5, "y": 4})
    c.eq(_cell(_result(res)).get("source_id"), 1, "C17 第二格读回来 source_id=1")

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok and _result(res).get("undone", 0) >= 1,
         "C18 一次 undo 撤掉整批", "undone>=1", _result(res))
    ok, res = call_tool(rpc, "tilemap.get_cell",
                        {"node": "/root/Main/Tiles", "x": 4, "y": 4})
    c.eq(_cell(_result(res)).get("empty"), True, "C19 第一格也回空（同一事务）")
    ok, res = call_tool(rpc, "tilemap.paint",
                        {"node": "/root/Main/Tiles", "cells": []})
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "C20 空 cells 回 -32602")

    ok, res = call_tool(rpc, "tilemap.get_cell",
                        {"node": "/root/Main", "x": 0, "y": 0})
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "C21 非 TileMap 节点回 -32602")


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

    batch = [
        {"x": 3, "y": 3, "z": 0, "item": 2, "orientation": 1},
        {"x": 4, "y": 3, "z": 0, "item": 2, "orientation": 1},
    ]
    ok, res = call_tool(rpc, "gridmap.paint",
                        {"node": "/root/Main/Grid", "cells": batch}, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_paint") is True and body.get("changed_count") == 2,
         "D13 paint dry_run 回两格待改", "changed_count=2", body)
    ok, res = call_tool(rpc, "gridmap.get_cell",
                        {"node": "/root/Main/Grid", "x": 3, "y": 3, "z": 0})
    c.eq(_cell(_result(res)).get("empty"), True, "D14 paint dry_run 没有改场景")

    ok, res = call_tool(rpc, "gridmap.paint",
                        {"node": "/root/Main/Grid", "cells": batch})
    body = _result(res)
    c.ok(ok and body.get("changed_count") == 2 and body.get("changed") is True,
         "D15 paint 真写入两格", "changed_count=2", body)
    ok, res = call_tool(rpc, "gridmap.get_cell",
                        {"node": "/root/Main/Grid", "x": 4, "y": 3, "z": 0})
    cell = _cell(_result(res))
    c.eq(cell.get("item"), 2, "D16 第二格读回来 item=2")
    c.eq(cell.get("orientation"), 1, "D17 第二格读回来 orientation=1")

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok and _result(res).get("undone", 0) >= 1,
         "D18 一次 undo 撤掉整批", "undone>=1", _result(res))
    ok, res = call_tool(rpc, "gridmap.get_cell",
                        {"node": "/root/Main/Grid", "x": 3, "y": 3, "z": 0})
    c.eq(_cell(_result(res)).get("empty"), True, "D19 第一格也回空（同一事务）")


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

    ok, res = call_tool(rpc, "audio.bus.create", {"name": "P5Bus"}, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_create") is True,
         "E12 bus.create dry_run 回 would_create=true", True, body)
    ok, res = call_tool(rpc, "audio.bus.list", {})
    c.ok("P5Bus" not in [b.get("name") for b in (_result(res).get("buses") or [])],
         "E13 dry_run 没有真的建总线")

    ok, res = call_tool(rpc, "audio.bus.create", {"name": "P5Bus"})
    body = _result(res)
    c.ok(ok and body.get("created") is True, "E14 真建总线回 created=true", True, body)
    p5_index = body.get("index")
    c.ok(isinstance(p5_index, int) and p5_index >= 1, "E15 新总线索引在 Master 之后", ">=1", p5_index)
    ok, res = call_tool(rpc, "audio.bus.create", {"name": "P5Bus"})
    c.eq(None if ok else res.code, E_CONFLICT, "E16 重名总线回 -32014")

    ok, res = call_tool(rpc, "audio.effect.add",
                        {"bus": "P5Bus", "type": "AudioEffectReverb"}, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_add") is True,
         "E17 effect.add dry_run 回 would_add=true", True, body)
    ok, res = call_tool(rpc, "audio.bus.list", {})
    p5_bus = next((b for b in (_result(res).get("buses") or []) if b.get("name") == "P5Bus"), {})
    c.eq(p5_bus.get("effects"), [], "E18 dry_run 没有真的挂效果器")

    ok, res = call_tool(rpc, "audio.effect.add",
                        {"bus": "P5Bus", "type": "AudioEffectReverb"})
    body = _result(res)
    c.ok(ok and body.get("added") is True and body.get("index") == 0,
         "E19 真挂效果器回 added/index=0", "index=0", body)
    c.eq(body.get("enabled"), True, "E20 新效果器默认启用")

    ok, res = call_tool(rpc, "audio.effect.set",
                        {"bus": "P5Bus", "effect": 0, "enabled": False})
    body = _result(res)
    c.ok(ok and body.get("changed") is True and body.get("new_enabled") is False,
         "E21 停用效果器 changed=true", True, body)
    ok, res = call_tool(rpc, "audio.bus.list", {})
    p5_bus = next((b for b in (_result(res).get("buses") or []) if b.get("name") == "P5Bus"), {})
    effects = p5_bus.get("effects") or []
    c.eq(len(effects), 1, "E22 读回来链上有一个效果器")
    c.eq(effects[0].get("enabled") if effects else None, False,
         "E23 读回来效果器是停用状态")

    ok, res = call_tool(rpc, "audio.effect.remove",
                        {"bus": "P5Bus", "effect": 0})
    body = _result(res)
    c.ok(ok and body.get("removed") is True and body.get("effect_count") == 0,
         "E24 摘掉效果器后 count=0", 0, body)

    ok, res = call_tool(rpc, "audio.bus.delete", {"bus": "P5Bus"}, dry_run=True)
    c.ok(ok and _result(res).get("would_delete") is True,
         "E25 bus.delete dry_run 回 would_delete=true", True, _result(res))
    ok, res = call_tool(rpc, "audio.bus.delete", {"bus": "P5Bus"})
    body = _result(res)
    c.ok(ok and body.get("deleted") is True, "E26 真删总线回 deleted=true", True, body)
    ok, res = call_tool(rpc, "audio.bus.list", {})
    c.ok("P5Bus" not in [b.get("name") for b in (_result(res).get("buses") or [])],
         "E27 读回来 P5Bus 已不存在")
    ok, res = call_tool(rpc, "audio.bus.delete", {"bus": "Master"})
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "E28 删除 Master 回 -32602")

    # 恢复原值：同一进程后面的组不该听到测试改过的音量。
    call_tool(rpc, "audio.bus.set", {"bus": name, "volume_db": old_volume, "mute": old_mute})


def _group_audio_layout(c, rpc):
    path = "user://p9_bus_layout.tres"
    ok, res = call_tool(rpc, "audio.layout.save", {"path": path, "overwrite": True}, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_save") is True,
         "H1 audio.layout.save dry_run 回 would_save=true", True, body)
    c.ok(isinstance(body.get("buses"), list) and body.get("bus_count") == len(body.get("buses") or []),
         "H2 dry_run 回包总线表与 bus_count 一致", "count==len", body)

    ok, res = call_tool(rpc, "audio.layout.save", {"path": path, "overwrite": True})
    c.eq(None if ok else res.code, E_CONFIRM, "H3 不带票保存回 -32012")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    c.ok(bool(token), "H4 保存回包带 confirm_token", "非空", token)
    if token:
        ok, res = call_tool(rpc, "audio.layout.save", {"path": path, "overwrite": True}, confirm=token)
        body = _result(res)
        c.ok(ok and body.get("saved") is True, "H5 带票保存成功", True, body)
        c.ok(int(body.get("bytes", 0)) > 0, "H6 保存文件非空", ">0", body.get("bytes"))

    ok, res = call_tool(rpc, "audio.layout.save", {"path": path})
    c.eq(None if ok else res.code, E_PRECONDITION,
         "H7 已存在且 overwrite=false 回 -32011")

    ok, res = call_tool(rpc, "audio.layout.load", {"path": path}, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_load") is True,
         "H8 audio.layout.load dry_run 回 would_load=true", True, body)

    # 先把 Master 音量改掉，再从盘加载，验"真的换了总线表"而不是只回 loaded。
    ok, res = call_tool(rpc, "audio.bus.list", {})
    master = next((b for b in (_result(res).get("buses") or []) if b.get("name") == "Master"), {})
    saved_volume = master.get("volume_db")
    ok, res = call_tool(rpc, "audio.bus.set", {"bus": "Master", "volume_db": -20.0})
    c.ok(ok, "H9 先把 Master 音量改成 -20", "成功", getattr(res, "message", ""))

    ok, res = call_tool(rpc, "audio.layout.load", {"path": path})
    c.eq(None if ok else res.code, E_CONFIRM, "H10 不带票加载回 -32012")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    c.ok(bool(token), "H11 加载回包带 confirm_token", "非空", token)
    if token:
        ok, res = call_tool(rpc, "audio.layout.load", {"path": path}, confirm=token)
        body = _result(res)
        c.ok(ok and body.get("loaded") is True, "H12 带票加载成功", True, body)
        ok, res = call_tool(rpc, "audio.bus.list", {})
        now = next((b for b in (_result(res).get("buses") or []) if b.get("name") == "Master"), {})
        c.ok(abs(float(now.get("volume_db", 999)) - float(saved_volume)) < 0.01,
             "H13 加载后 Master 音量回到保存时的值", saved_volume, now.get("volume_db"))

    ok, res = call_tool(rpc, "audio.layout.load", {"path": "user://no_such_p9_layout.tres"})
    c.eq(None if ok else res.code, E_NOT_FOUND, "H14 加载不存在的布局回 -32007")

    ok, res = call_tool(rpc, "audio.layout.save", {"path": "user://p9_layout.txt"})
    c.eq(None if ok else res.code, E_INVALID_PARAMS, "H15 非 .tres/.res 后缀回 -32602")

    # H16 起：set_default=true 写 project.godot；测完把原文件写回去。
    ok, res = call_tool(rpc, "fs.read", {"path": "res://project.godot"})
    project_text = _result(res).get("content", "") if ok else ""
    default_path = "user://p9_bus_layout_default.tres"
    ok, res = call_tool(rpc, "audio.layout.save", {
        "path": default_path, "overwrite": True, "set_default": True}, dry_run=True)
    c.eq(_result(res).get("would_set_default"), True,
         "H16 set_default=true 的 dry_run 回 would_set_default=true")
    ok, res = call_tool(rpc, "audio.layout.save", {
        "path": default_path, "overwrite": True, "set_default": True})
    c.eq(None if ok else res.code, E_CONFIRM, "H17 set_default 也要确认门")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    if token:
        ok, res = call_tool(rpc, "audio.layout.save", {
            "path": default_path, "overwrite": True, "set_default": True}, confirm=token)
        body = _result(res)
        c.ok(ok and body.get("saved") is True and body.get("default_updated") is True,
             "H18 保存并写默认布局成功", "default_updated=true", body)
        c.eq(body.get("default_layout"), default_path,
             "H19 回包里的 default_layout 是新路径")
    if project_text:
        ok, res = call_tool(rpc, "fs.write", {
            "path": "res://project.godot", "content": project_text})
        token = (getattr(res, "data", None) or {}).get("confirm_token")
        if token:
            ok, res = call_tool(rpc, "fs.write", {
                "path": "res://project.godot", "content": project_text}, confirm=token)
        c.ok(ok, "H20 还原 project.godot（不让测试夹具进改动）", "成功", getattr(res, "message", ""))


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

    ok, res = call_tool(rpc, "resource.material.texture", {
        "path": MATERIAL, "texture": TEXTURE}, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_set") is True and body.get("new_texture") == TEXTURE,
         "F16 texture dry_run 回计划贴图路径", TEXTURE, body)
    ok, res = call_tool(rpc, "resource.material.get", {
        "path": MATERIAL, "property": "albedo_texture"})
    c.eq((_result(res).get("properties") or {}).get("albedo_texture"), None,
         "F17 dry_run 没有真的换贴图")

    ok, res = call_tool(rpc, "resource.material.texture", {
        "path": MATERIAL, "texture": TEXTURE})
    c.eq(None if ok else res.code, E_CONFIRM, "F18 不带票换贴图回 -32012")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    c.ok(bool(token), "F19 换贴图回包带 confirm_token", "非空", token)
    if token:
        ok, res = call_tool(rpc, "resource.material.texture", {
            "path": MATERIAL, "texture": TEXTURE}, confirm=token)
        body = _result(res)
        c.ok(ok and body.get("changed") is True, "F20 带票换贴图成功", True, body)
        c.eq(body.get("new_texture"), TEXTURE, "F21 回包 new_texture 是新路径")

    ok, res = call_tool(rpc, "resource.material.get", {
        "path": MATERIAL, "property": "albedo_texture"})
    texture = (_result(res).get("properties") or {}).get("albedo_texture")
    c.ok(isinstance(texture, str) and texture.endswith("p5_texture.tres"),
         "F22 读回来贴图资源指向新路径", "*p5_texture.tres", texture)

    ok, res = call_tool(rpc, "resource.material.texture", {
        "path": MATERIAL, "texture": ""})
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    c.eq(None if ok else res.code, E_CONFIRM, "F23 清除贴图也要确认")
    if token:
        ok, res = call_tool(rpc, "resource.material.texture", {
            "path": MATERIAL, "texture": ""}, confirm=token)
        body = _result(res)
        c.ok(ok and body.get("changed") is True and body.get("new_texture") == "",
             "F24 带票清除贴图", "new_texture=''", body)
    ok, res = call_tool(rpc, "resource.material.get", {
        "path": MATERIAL, "property": "albedo_texture"})
    c.eq((_result(res).get("properties") or {}).get("albedo_texture"), None,
         "F25 读回来贴图已清空")

    # F26 起：点号深层路径（next_pass 是子材质对象）。
    ok, res = call_tool(rpc, "resource.material.get", {
        "path": MATERIAL, "property": "next_pass.albedo_color"})
    body = _result(res)
    c.ok(ok and body.get("target_class") == "StandardMaterial3D",
         "F26 deep get 回 target_class=StandardMaterial3D",
         "StandardMaterial3D", body.get("target_class"))
    deep_color = (body.get("properties") or {}).get("next_pass.albedo_color")
    c.ok(isinstance(deep_color, str) and deep_color.lower().startswith("#0000ff"),
         "F27 next_pass.albedo_color 初始是蓝色", "#0000ff...", deep_color)

    ok, res = call_tool(rpc, "resource.material.set", {
        "path": MATERIAL, "property": "next_pass.albedo_color",
        "value": "#ff00ff", "value_type": "string",
    })
    c.eq(None if ok else res.code, E_CONFIRM, "F28 deep set 不带票回 -32012")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    c.ok(bool(token), "F29 deep set 回包带 confirm_token", "非空", token)
    if token:
        ok, res = call_tool(rpc, "resource.material.set", {
            "path": MATERIAL, "property": "next_pass.albedo_color",
            "value": "#ff00ff", "value_type": "string",
        }, confirm=token)
        body = _result(res)
        c.ok(ok and body.get("changed") is True, "F30 deep set 带票写入成功", True, body)
        c.eq(body.get("target_class"), "StandardMaterial3D",
             "F31 deep set 回包 target_class 正确")

    ok, res = call_tool(rpc, "resource.material.get", {
        "path": MATERIAL, "property": "next_pass.albedo_color"})
    deep_color = (_result(res).get("properties") or {}).get("next_pass.albedo_color")
    c.ok(isinstance(deep_color, str) and deep_color.lower().startswith("#ff00ff"),
         "F32 读回来子材质颜色已变", "#ff00ff...", deep_color)

    ok, res = call_tool(rpc, "resource.material.get", {
        "path": MATERIAL, "property": "albedo_color.nope"})
    c.eq(None if ok else res.code, E_INVALID_PARAMS,
         "F33 标量后面继续点回 -32602")
    c.eq((getattr(res, "data", None) or {}).get("expected"), "Object",
         "F34 错误里写明 expected=Object")

    ok, res = call_tool(rpc, "resource.material.get", {
        "path": MATERIAL, "property": "next_pass.nope"})
    c.eq(None if ok else res.code, E_NOT_FOUND,
         "F35 子对象上没有的属性回 -32007")

    # F36 起：save=true 真的落盘（用 user:// 临时副本，不碰仓库夹具）。
    save_path = f"user://p9_material_save_{uuid.uuid4().hex[:8]}.tres"
    ok, res = call_tool(rpc, "fs.read", {"path": MATERIAL})
    source = _result(res).get("content", "") if ok else ""
    ok, res = call_tool(rpc, "fs.write", {"path": save_path, "content": source})
    c.ok(ok, "F36 材质副本写入 user://", "成功", getattr(res, "message", ""))
    if ok:
        ok, res = call_tool(rpc, "resource.material.set", {
            "path": save_path, "property": "albedo_color", "value": "#00ff00",
            "value_type": "string", "save": True,
        })
        c.eq(None if ok else res.code, E_CONFIRM, "F37 save=true 不带票回 -32012")
        token = (getattr(res, "data", None) or {}).get("confirm_token")
        if token:
            ok, res = call_tool(rpc, "resource.material.set", {
                "path": save_path, "property": "albedo_color", "value": "#00ff00",
                "value_type": "string", "save": True,
            }, confirm=token)
            body = _result(res)
            c.ok(ok and body.get("changed") is True and body.get("saved") is True,
                 "F38 save=true 带票写入并落盘", "saved=true", body)
        else:
            c.ok(False, "F38 save=true 回包带 confirm_token", "非空", token)
        ok, res = call_tool(rpc, "fs.read", {"path": save_path})
        content = _result(res).get("content", "") if ok else ""
        c.ok("Color(0, 1, 0, 1)" in content,
             "F39 磁盘文件里的 albedo_color 已变绿", "Color(0, 1, 0, 1)", content[:160])
        ok, res = call_tool(rpc, "fs.delete", {"path": save_path})
        token = (getattr(res, "data", None) or {}).get("confirm_token")
        if token:
            ok, res = call_tool(rpc, "fs.delete", {"path": save_path}, confirm=token)
        c.ok(ok, "F40 清理临时材质副本", "成功", getattr(res, "message", ""))


def _group_resource_lifecycle(c, rpc):
    """resource.load / resource.save：路径 → 句柄 → 再落盘。"""
    ok, res = call_tool(rpc, "resource.load", {"path": MATERIAL})
    body = _result(res)
    handle = body.get("handle")
    c.ok(ok and isinstance(handle, int) and handle > 0,
         "I1 resource.load 返回句柄", "handle>0", body)
    c.eq(body.get("class"), "StandardMaterial3D", "I2 load 回包类名正确")
    c.eq(body.get("path"), MATERIAL, "I3 load 回包路径正确")

    ok2, res2 = call_tool(rpc, "resource.load", {"path": MATERIAL})
    body2 = _result(res2)
    c.eq(None if not ok2 else body2.get("handle"), handle,
         "I4 同一路径重复 load 复用同一个句柄")

    ok, res = call_tool(rpc, "resource.get", {
        "handle": handle, "properties": ["albedo_color"]})
    props = _result(res).get("properties") or {}
    c.ok(ok and props.get("albedo_color") is not None,
         "I5 resource.get 能读 load 出来的句柄", "albedo_color 非空", props)

    save_path = f"user://p11_resource_{uuid.uuid4().hex[:8]}.tres"
    ok, res = call_tool(rpc, "resource.save", {
        "handle": handle, "path": save_path}, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_save") is True and body.get("exists") is False,
         "I6a resource.save dry_run 回 would_save 且 exists=false", True, body)
    ok, res = call_tool(rpc, "fs.read", {"path": save_path})
    c.eq(None if ok else res.code, E_NOT_FOUND,
         "I6b dry_run 没有落盘")

    ok, res = call_tool(rpc, "resource.save", {
        "handle": handle, "path": save_path})
    c.eq(None if ok else res.code, E_CONFIRM,
         "I6 resource.save 不带票回 -32012")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    if token:
        ok, res = call_tool(rpc, "resource.save", {
            "handle": handle, "path": save_path}, confirm=token)
        body = _result(res)
        c.ok(ok and body.get("saved") is True,
             "I7 resource.save 带票落盘", "saved=true", body)
    else:
        c.ok(False, "I7 resource.save 回包带 confirm_token", "非空", token)

    ok, res = call_tool(rpc, "fs.read", {"path": save_path})
    content = _result(res).get("content", "") if ok else ""
    c.ok('[gd_resource type="StandardMaterial3D"' in content and "albedo_color" in content,
         "I8 落盘文件是材质资源且含 albedo_color", "gd_resource + albedo_color", content[:160])

    ok, res = call_tool(rpc, "resource.save", {
        "handle": handle, "path": save_path})
    c.eq(None if ok else res.code, E_CONFLICT,
         "I9 已存在且 overwrite=false 回 -32014")

    ok, res = call_tool(rpc, "resource.save", {
        "handle": handle, "path": save_path, "overwrite": True})
    c.eq(None if ok else res.code, E_CONFIRM,
         "I9a overwrite=true 仍要确认")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    if token:
        ok, res = call_tool(rpc, "resource.save", {
            "handle": handle, "path": save_path, "overwrite": True}, confirm=token)
        body = _result(res)
        c.ok(ok and body.get("saved") is True and body.get("overwrote") is True,
             "I9b 带票覆盖成功且 overwrote=true", True, body)
    else:
        c.ok(False, "I9b 覆盖回包带 confirm_token", "非空", token)

    ok, res = call_tool(rpc, "resource.load", {
        "path": MATERIAL, "type": "Texture2D"})
    c.eq(None if ok else res.code, E_INVALID_PARAMS,
         "I10 类型提示不匹配回 -32602")

    ok, res = call_tool(rpc, "resource.load", {
        "path": "res://p11_does_not_exist.tres"})
    c.eq(None if ok else res.code, E_NOT_FOUND,
         "I11 加载不存在的资源回 -32007")

    ok, res = call_tool(rpc, "fs.delete", {"path": save_path})
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    if token:
        ok, res = call_tool(rpc, "fs.delete", {"path": save_path}, confirm=token)
    c.ok(ok, "I12 清理临时资源文件", "成功", getattr(res, "message", ""))


def _group_resource_create_release(c, rpc):
    """resource.create / resource.release：新建、拒绝非资源、显式释放。"""
    ok, res = call_tool(rpc, "resource.create", {
        "type": "StandardMaterial3D"}, dry_run=True)
    body = _result(res)
    c.ok(ok and body.get("would_create") is True and "handle" not in body,
         "J1 create dry_run 不创建、不发句柄", True, body)

    ok, res = call_tool(rpc, "resource.create", {"type": "StandardMaterial3D"})
    body = _result(res)
    handle = body.get("handle")
    c.ok(ok and isinstance(handle, int) and handle > 0,
         "J2 create 返回句柄", "handle>0", body)
    c.eq(body.get("class"), "StandardMaterial3D", "J3 create 回包类名正确")

    ok, res = call_tool(rpc, "resource.create", {"type": "Node3D"})
    c.eq(None if ok else res.code, E_INVALID_PARAMS,
         "J4 非 Resource 类回 -32602")
    c.eq((getattr(res, "data", None) or {}).get("expected"), "Resource",
         "J5 错误 data.expected=Resource")

    ok, res = call_tool(rpc, "resource.create", {"type": "NoSuchP12Class"})
    c.eq(None if ok else res.code, E_NOT_FOUND,
         "J6 未知类回 -32007")

    ok, res = call_tool(rpc, "resource.get", {
        "handle": handle, "properties": ["albedo_color"]})
    c.ok(ok and (_result(res).get("properties") or {}).get("albedo_color") is not None,
         "J7 create 出来的句柄可被 resource.get 读", "albedo_color 非空", _result(res))

    ok, res = call_tool(rpc, "resource.release", {"handle": handle})
    body = _result(res)
    c.ok(ok and body.get("released") is True and body.get("class") == "StandardMaterial3D",
         "J8 release 成功并回 released=true", True, body)

    ok, res = call_tool(rpc, "resource.get", {
        "handle": handle, "properties": ["albedo_color"]})
    c.eq(None if ok else res.code, E_STALE_HANDLE,
         "J9 release 后旧句柄回 -32006")

    ok, res = call_tool(rpc, "resource.release", {"handle": handle})
    c.eq(None if ok else res.code, E_STALE_HANDLE,
         "J10 重复 release 回 -32006")


def _group_scene_identity(c, rpc):
    """scene.node.rename / duplicate / signal.disconnect：改完读回来、撤销再重做。"""

    def find_handle(path, label):
        ok, res = call_tool(rpc, "scene.node.find", {"path": path})
        body = _result(res)
        matches = body.get("matches") or []
        handle = matches[0].get("handle") if matches else None
        c.ok(ok and isinstance(handle, int) and handle > 0, label,
             "handle>0", body)
        return handle if isinstance(handle, int) and handle > 0 else None

    tiles = find_handle("/root/Main/Tiles", "K1 找到 Tiles 句柄")
    if tiles is None:
        return

    ok, res = call_tool(rpc, "scene.node.rename", {
        "handle": tiles, "name": "TilesRenamed"}, dry_run=True)
    c.ok(ok and (res or {}).get("dry_run") is True,
         "K2 rename dry_run 返回计划", True, _result(res))

    ok, res = call_tool(rpc, "scene.node.find", {"path": "/root/Main/Tiles"})
    c.ok(ok, "K3 dry_run 没有真的改名", "旧路径仍可查", _describe(ok, res))

    ok, res = call_tool(rpc, "scene.node.rename", {
        "handle": tiles, "name": "TilesRenamed"})
    body = _result(res)
    c.ok(ok and body.get("old_name") == "Tiles" and body.get("name") == "TilesRenamed"
         and body.get("renamed") is True,
         "K4 rename 回包 old_name/name/renamed 正确", True, body)

    ok, res = call_tool(rpc, "scene.node.find", {"path": "/root/Main/Tiles"})
    c.eq(None if ok else res.code, E_NOT_FOUND, "K5 改名后旧路径查不到")

    renamed = find_handle("/root/Main/TilesRenamed", "K6 新路径能查到")
    if renamed is None:
        return

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok, "K7 undo 撤掉 rename", True, _describe(ok, res))
    ok, res = call_tool(rpc, "scene.node.find", {"path": "/root/Main/Tiles"})
    c.ok(ok, "K8 undo 后旧名字恢复", "旧路径可查", _describe(ok, res))
    ok, res = call_tool(rpc, "scene.node.find", {"path": "/root/Main/TilesRenamed"})
    c.eq(None if ok else res.code, E_NOT_FOUND, "K9 undo 后新名字消失")

    ok, res = call_tool(rpc, "editor.redo", {"steps": 1, "agent_only": True})
    c.ok(ok, "K10 redo 重新改名", True, _describe(ok, res))
    find_handle("/root/Main/TilesRenamed", "K11 redo 后新路径可查")
    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok, "K12 收尾再 undo", True, _describe(ok, res))

    ok, res = call_tool(rpc, "scene.node.duplicate", {
        "handle": tiles, "name": "TilesCopy"})
    body = _result(res)
    copy_handle = body.get("handle")
    c.ok(ok and isinstance(copy_handle, int) and copy_handle > 0,
         "K13 duplicate 返回新句柄", "handle>0", body)
    c.eq(body.get("path"), "/root/Main/TilesCopy", "K14 duplicate 路径正确")
    c.ok(int(body.get("node_count") or 0) >= 1,
         "K15 duplicate 回 node_count", ">=1", body.get("node_count"))

    ok, res = call_tool(rpc, "scene.node.find", {"path": "/root/Main/TilesCopy"})
    c.ok(ok, "K16 复制出的节点在场景里", "路径可查", _describe(ok, res))

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok, "K17 undo 撤掉 duplicate", True, _describe(ok, res))
    ok, res = call_tool(rpc, "scene.node.find", {"path": "/root/Main/TilesCopy"})
    c.eq(None if ok else res.code, E_NOT_FOUND, "K18 undo 后复制节点消失")

    ok, res = call_tool(rpc, "editor.redo", {"steps": 1, "agent_only": True})
    c.ok(ok, "K19 redo 重新复制", True, _describe(ok, res))
    find_handle("/root/Main/TilesCopy", "K20 redo 后复制节点回来")
    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok, "K21 收尾再 undo duplicate", True, _describe(ok, res))

    main = find_handle("/root/Main", "K22 找到 Main 句柄")
    if main is None:
        return
    connect_args = {"handle": main, "signal": "renamed",
                    "target": tiles, "method": "queue_free"}
    ok, res = call_tool(rpc, "scene.signal.connect", connect_args)
    c.ok(ok, "K23 先建立一条连接", True, _describe(ok, res))

    ok, res = call_tool(rpc, "scene.signal.disconnect", connect_args)
    body = _result(res)
    c.ok(ok and (body.get("connection") or {}).get("flags") == 0,
         "K24 disconnect 回原 flags", 0, body)

    ok, res = call_tool(rpc, "scene.signal.disconnect", connect_args)
    c.eq(None if ok else res.code, E_CONFLICT, "K25 重复断开回 conflict")
    c.eq((getattr(res, "data", None) or {}).get("reason"), "not_connected",
         "K26 重复断开的 reason=not_connected")

    ok, res = call_tool(rpc, "scene.signal.connect", connect_args)
    c.ok(ok, "K27 断开后可以重新连接（证明真的断了）", True, _describe(ok, res))
    ok, res = call_tool(rpc, "scene.signal.disconnect", connect_args)
    c.ok(ok, "K28 收尾断开连接", True, _describe(ok, res))


def _group_scene_extensions(c, rpc):
    """P14：节点组 / PackedScene 实例化 / signal.emit / scene.save / scene.new。"""

    def find_handle(path, label):
        ok, res = call_tool(rpc, "scene.node.find", {"path": path})
        body = _result(res)
        matches = body.get("matches") or []
        handle = matches[0].get("handle") if matches else None
        c.ok(ok and isinstance(handle, int) and handle > 0, label,
             "handle>0", body)
        return handle if isinstance(handle, int) and handle > 0 else None

    tiles = find_handle("/root/Main/Tiles", "L1 找到 Tiles 句柄")
    main = find_handle("/root/Main", "L2 找到 Main 句柄")
    if tiles is None or main is None:
        return

    ok, res = call_tool(rpc, "scene.node.group.add", {
        "handle": tiles, "group": "p14_group", "persistent": True}, dry_run=True)
    c.ok(ok and (res or {}).get("dry_run") is True,
         "L3 group.add dry_run 返回计划", True, _result(res))
    ok, res = call_tool(rpc, "scene.node.find", {"path": "/root/Main/Tiles"})
    c.ok(ok, "L4 group.add dry_run 没有改场景", "仍可查", _describe(ok, res))

    ok, res = call_tool(rpc, "scene.node.group.add", {
        "handle": tiles, "group": "p14_group", "persistent": True})
    body = _result(res)
    c.ok(ok and body.get("added") is True and body.get("persistent") is True,
         "L5 group.add 真写回 added=true / persistent=true", True, body)
    groups = body.get("groups") or []
    c.ok(any(g.get("name") == "p14_group" and g.get("persistent") is True
             for g in groups),
         "L6 回包 groups 里能看到 persistent 组", True, groups)

    ok, res = call_tool(rpc, "scene.node.group.add", {
        "handle": tiles, "group": "p14_group", "persistent": True})
    body = _result(res)
    c.ok(ok and body.get("added") is False,
         "L7 重复加入同组是幂等的 added=false", True, body)

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok, "L8 undo 撤掉 group.add", True, _describe(ok, res))
    ok, res = call_tool(rpc, "scene.node.group.remove", {
        "handle": tiles, "group": "p14_group"})
    c.eq(None if ok else res.code, E_CONFLICT, "L9 undo 后组里没有这个节点")
    c.eq((getattr(res, "data", None) or {}).get("reason"), "not_in_group",
         "L10 不在组里的 reason=not_in_group")

    ok, res = call_tool(rpc, "editor.redo", {"steps": 1, "agent_only": True})
    c.ok(ok, "L11 redo 重新加入组", True, _describe(ok, res))
    ok, res = call_tool(rpc, "scene.node.group.remove", {
        "handle": tiles, "group": "p14_group"})
    body = _result(res)
    c.ok(ok and body.get("removed") is True and body.get("persistent") is True,
         "L12 group.remove 真写回 removed=true / 原 persistent=true", True, body)

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok, "L13 undo 撤掉 group.remove", True, _describe(ok, res))
    ok, res = call_tool(rpc, "scene.node.group.remove", {
        "handle": tiles, "group": "p14_group"})
    c.ok(ok, "L14 收尾移出组", True, _describe(ok, res))

    ok, res = call_tool(rpc, "scene.instantiate", {
        "parent": main, "path": "res://p5.tscn", "name": "P14Inst"}, dry_run=True)
    c.ok(ok and (res or {}).get("dry_run") is True,
         "L15 instantiate dry_run 返回计划", True, _result(res))
    ok, res = call_tool(rpc, "scene.node.find", {"path": "/root/Main/P14Inst"})
    c.eq(None if ok else res.code, E_NOT_FOUND, "L16 dry_run 没有挂进场景")

    ok, res = call_tool(rpc, "scene.instantiate", {
        "parent": main, "path": "res://p5.tscn", "name": "P14Inst"})
    body = _result(res)
    inst_handle = body.get("handle")
    c.ok(ok and isinstance(inst_handle, int) and inst_handle > 0,
         "L17 instantiate 返回新句柄", "handle>0", body)
    c.eq(body.get("path"), "/root/Main/P14Inst", "L18 instantiate 路径正确")
    c.ok(int(body.get("node_count") or 0) >= 4,
         "L19 instantiate 回 node_count>=4", ">=4", body.get("node_count"))
    ok, res = call_tool(rpc, "scene.node.find", {"path": "/root/Main/P14Inst"})
    c.ok(ok, "L20 实例在场景里", "路径可查", _describe(ok, res))

    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok, "L21 undo 撤掉 instantiate", True, _describe(ok, res))
    ok, res = call_tool(rpc, "scene.node.find", {"path": "/root/Main/P14Inst"})
    c.eq(None if ok else res.code, E_NOT_FOUND, "L22 undo 后实例消失")
    ok, res = call_tool(rpc, "editor.redo", {"steps": 1, "agent_only": True})
    c.ok(ok, "L23 redo 重新实例化", True, _describe(ok, res))
    find_handle("/root/Main/P14Inst", "L24 redo 后实例回来")
    ok, res = call_tool(rpc, "editor.undo", {"steps": 1, "agent_only": True})
    c.ok(ok, "L25 收尾再 undo instantiate", True, _describe(ok, res))

    ok, res = call_tool(rpc, "scene.signal.connect", {
        "handle": main, "signal": "tree_entered",
        "target": tiles, "method": "get_name"})
    c.ok(ok, "L26a 先接一个无副作用的监听者", True, _describe(ok, res))

    ok, res = call_tool(rpc, "scene.signal.emit", {
        "handle": main, "signal": "tree_entered"}, dry_run=True)
    c.ok(ok and _result(res).get("would_emit") is True,
         "L26 signal.emit dry_run 只校验", True, _result(res))
    ok, res = call_tool(rpc, "scene.signal.emit", {
        "handle": main, "signal": "tree_entered"})
    c.eq(None if ok else res.code, E_CONFIRM, "L27 signal.emit 不带票回 -32012")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    c.ok(bool(token), "L28 signal.emit 回包带 confirm_token", "非空", token)
    if token:
        ok, res = call_tool(rpc, "scene.signal.emit", {
            "handle": main, "signal": "tree_entered"}, confirm=token)
        body = _result(res)
        c.ok(ok and body.get("emitted") is True and body.get("listeners") == 1,
             "L29 带票触发信号并投递给监听者", True, _describe(ok, res))
    ok, res = call_tool(rpc, "scene.signal.disconnect", {
        "handle": main, "signal": "tree_entered",
        "target": tiles, "method": "get_name"})
    c.ok(ok, "L29a 收尾断开测试监听", True, _describe(ok, res))

    save_path = "res://p14_save_test.tscn"
    ok, res = call_tool(rpc, "scene.save", {
        "path": save_path, "overwrite": False}, dry_run=True)
    c.ok(ok and _result(res).get("would_save") is True,
         "L30 scene.save dry_run 返回计划", True, _result(res))
    ok, res = call_tool(rpc, "scene.save", {"path": save_path, "overwrite": False})
    body = _result(res)
    c.ok(ok and body.get("saved") is True, "L31 scene.save 另存成功", True, body)
    ok, res = call_tool(rpc, "fs.read", {"path": save_path})
    c.ok(ok and "[gd_scene" in (_result(res).get("content") or ""),
         "L32 另存出的场景文件非空", "含 [gd_scene", _result(res).get("content", "")[:80])

    ok, res = call_tool(rpc, "scene.save", {"path": save_path, "overwrite": False})
    c.eq(None if ok else res.code, E_CONFLICT, "L33 已存在且 overwrite=false 回 conflict")
    ok, res = call_tool(rpc, "scene.save", {"path": save_path, "overwrite": True})
    c.ok(ok, "L34 overwrite=true 允许覆盖", True, _describe(ok, res))

    ok, res = call_tool(rpc, "fs.delete", {"path": save_path})
    c.eq(None if ok else res.code, E_CONFIRM, "L35 清理另存文件要确认")
    token = (getattr(res, "data", None) or {}).get("confirm_token")
    if token:
        ok, res = call_tool(rpc, "fs.delete", {"path": save_path}, confirm=token)
        c.ok(ok, "L36 清理另存文件", True, _describe(ok, res))

    ok, res = call_tool(rpc, "scene.new", {}, dry_run=True)
    c.ok(ok and _result(res).get("would_create") is True,
         "L37 scene.new dry_run 返回计划", True, _result(res))
    ok, res = call_tool(rpc, "scene.new", {})
    body = _result(res)
    c.ok(ok and body.get("created") is True and isinstance(body.get("index"), int),
         "L38 scene.new 真新建空场景", True, body)


GROUPS = [
    ("A 工具面", _group_surface),
    ("B animation", _group_animation),
    ("G animation keyframes", _group_keyframes),
    ("C tilemap", _group_tilemap),
    ("D gridmap", _group_gridmap),
    ("E audio", _group_audio),
    ("H audio layout", _group_audio_layout),
    ("F material", _group_material),
    ("I resource lifecycle", _group_resource_lifecycle),
    ("J resource create/release", _group_resource_create_release),
    ("K scene identity", _group_scene_identity),
    ("L scene extensions", _group_scene_extensions),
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
    c.eq(len(P5_TOOLS), 26, "P5 工具名有 26 个")
    c.eq(len(set(P5_TOOLS)), 26, "P5 工具名无重复")
    c.ok(WRITE_TOOLS == 96, "写档工具数常量是 96", 96, WRITE_TOOLS)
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
