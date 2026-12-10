"""G17 high-level material tools: query, create/apply, shader uniforms, textures.

The fixture is copied to a temporary directory so saved .tres files never touch
the checked-in tree. All edits go through the real external bridge and real
Material / ShaderMaterial instances inside the editor process.
"""
from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: str = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def structured_error(
    engine: V2Engine,
    name: str,
    arguments: dict,
    *,
    dry_run: bool = False,
    confirm: bool = False,
) -> dict:
    params = {"name": name, "arguments": arguments, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"])}
    return reply.get("result", {}).get("structuredContent", {})


def query(engine: V2Engine, **extra: object) -> dict:
    return engine.tool("material.query", dict(extra))["data"]


def mutate(engine: V2Engine, arguments: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    return engine.tool("material.mutate", arguments, dry_run=dry_run, confirm=confirm)


def color_of(properties: dict, name: str = "albedo_color") -> list[float]:
    value = properties.get(name)
    return [round(float(channel), 4) for channel in value] if isinstance(value, list) else []


root = Path(tempfile.mkdtemp(prefix="g17-material-test-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g17-project", project)
    with V2Engine(exe=args.exe, project=project, token="g17") as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        check("tools list has material.query", "material.query" in names, sorted(names))
        check("tools list has material.mutate", "material.mutate" in names, sorted(names))
        check("tools list has at least 59 tools", len(names) >= 59, len(names))

        created = mutate(
            engine,
            {
                "action": "create",
                "type": "StandardMaterial3D",
                "properties": {
                    "albedo_color": [0.8, 0.2, 0.1, 1.0],
                    "roughness": 0.7,
                    "metallic": 0.3,
                },
            },
        )["data"]
        handle = int(created["handle"])
        check("create applies", created["applied"] is True, str(created))
        check("create returns handle", handle > 0, str(created))
        check("create type", created["type"] == "StandardMaterial3D", str(created))
        check("create is not saved by default", created["saved"] is False, str(created))
        check("create never records undo", created["undo_recorded"] is False, str(created))

        read = query(engine, handle=handle)
        check("query returns same handle", read["handle"] == handle, str(read))
        check("query type", read["type"] == "StandardMaterial3D", str(read))
        check("query initial color", color_of(read["properties"]) == [0.8, 0.2, 0.1, 1.0], str(read))
        check("query initial roughness", abs(float(read["properties"]["roughness"]) - 0.7) < 1e-4, str(read))
        check("query revision starts positive", read["revision"] >= 1, str(read))
        check("query handle count is positive", read["handle_count"] >= 1, str(read))

        no_props = query(engine, handle=handle, include_properties=False)
        check("query can omit properties", "properties" not in no_props, str(no_props))

        one_prop = query(engine, handle=handle, properties=["albedo_color"])
        check("query can select one property", list(one_prop["properties"].keys()) == ["albedo_color"], str(one_prop))

        dry = mutate(
            engine,
            {
                "action": "apply",
                "handle": handle,
                "operations": [{"op": "set", "property": "albedo_color", "value": [0.1, 0.2, 0.3, 1.0]}],
            },
            dry_run=True,
        )["data"]
        check("dry apply previews change", dry["changed"] is True, str(dry))
        check("dry apply not applied", dry["applied"] is False, str(dry))
        check("dry apply would_apply", dry["would_apply"] is True, str(dry))
        check("dry apply never records undo", dry["undo_recorded"] is False, str(dry))
        check("dry apply leaves live color", color_of(query(engine, handle=handle)["properties"]) == [0.8, 0.2, 0.1, 1.0])

        applied = mutate(
            engine,
            {
                "action": "apply",
                "handle": handle,
                "operations": [
                    {"op": "set", "property": "albedo_color", "value": [0.1, 0.2, 0.3, 1.0]},
                    {"op": "set", "property": "roughness", "value": 0.2},
                    {"op": "set", "property": "metallic", "value": 0.9},
                ],
            },
        )["data"]
        check("batch apply applies", applied["applied"] is True, str(applied))
        check("batch apply counts operations", applied["operation_count"] == 3, str(applied))
        check("batch apply reports three changes", len(applied["changes"]) == 3, str(applied))
        check("batch apply bumps revision", applied["revision"] == 2, str(applied))
        check("batch apply never records undo", applied["undo_recorded"] is False, str(applied))
        after = query(engine, handle=handle)
        check("batch apply color persisted", color_of(after["properties"]) == [0.1, 0.2, 0.3, 1.0], str(after))
        check("batch apply roughness persisted", abs(float(after["properties"]["roughness"]) - 0.2) < 1e-4, str(after))

        noop = mutate(
            engine,
            {
                "action": "apply",
                "handle": handle,
                "operations": [{"op": "set", "property": "roughness", "value": 0.2}],
            },
        )["data"]
        check("no-op apply reports no change", noop["changed"] is False, str(noop))
        check("no-op apply has empty changes", noop["changes"] == [], str(noop))
        check("no-op apply does not bump revision", noop["revision"] == 2, str(noop))

        textured = mutate(
            engine,
            {
                "action": "apply",
                "handle": handle,
                "operations": [{"op": "texture", "property": "albedo_texture", "texture": "res://g17_albedo.tres"}],
            },
        )["data"]
        check("texture operation applies", textured["applied"] is True, str(textured))
        texture_value = query(engine, handle=handle)["properties"]["albedo_texture"]
        check("texture is a resource descriptor", isinstance(texture_value, dict), str(texture_value))
        check("texture path is kept", texture_value.get("path") == "res://g17_albedo.tres", str(texture_value))
        check("texture reports its type", texture_value.get("type") == "GradientTexture2D", str(texture_value))

        cleared = mutate(
            engine,
            {
                "action": "apply",
                "handle": handle,
                "operations": [{"op": "texture", "property": "albedo_texture", "texture": ""}],
            },
        )["data"]
        check("empty texture path clears", cleared["changed"] is True, str(cleared))
        check("texture cleared", query(engine, handle=handle)["properties"]["albedo_texture"] is None)

        shader_created = mutate(
            engine,
            {
                "action": "create",
                "type": "ShaderMaterial",
                "shader": "res://g17_test.gdshader",
                "properties": {"tint": [0.25, 0.5, 0.75, 1.0]},
            },
        )["data"]
        shader_handle = int(shader_created["handle"])
        check("shader material created", shader_created["type"] == "ShaderMaterial", str(shader_created))
        shader_read = query(engine, handle=shader_handle)
        check("shader path is reported", shader_read["shader"]["path"] == "res://g17_test.gdshader", str(shader_read))
        parameter_names = {item["name"] for item in shader_read["shader_parameters"]}
        check("shader parameters include tint", "tint" in parameter_names, str(parameter_names))
        check("shader parameters include roughness", "roughness_value" in parameter_names, str(parameter_names))
        check("shader parameters include sampler", "albedo_tex" in parameter_names, str(parameter_names))
        tint_parameter = next(item for item in shader_read["shader_parameters"] if item["name"] == "tint")
        check("shader tint has source type", tint_parameter["type"] == "Color", str(tint_parameter))
        check("shader tint value", [round(float(v), 4) for v in tint_parameter["value"]] == [0.25, 0.5, 0.75, 1.0], str(tint_parameter))

        short_read = query(engine, handle=shader_handle, properties=["tint"])
        check("query accepts shader short name", [round(float(v), 4) for v in short_read["properties"]["tint"]] == [0.25, 0.5, 0.75, 1.0], str(short_read))

        without_parameters = query(engine, handle=shader_handle, include_shader_parameters=False)
        check("query can omit shader parameters", "shader_parameters" not in without_parameters, str(without_parameters))
        check("query still reports shader path", without_parameters["shader"]["path"] == "res://g17_test.gdshader", str(without_parameters))

        shader_applied = mutate(
            engine,
            {
                "action": "apply",
                "handle": shader_handle,
                "operations": [
                    {"op": "set", "property": "roughness_value", "value": 0.15},
                    {"op": "texture", "property": "albedo_tex", "texture": "res://g17_albedo2.tres"},
                ],
            },
        )["data"]
        check("shader batch applies", shader_applied["applied"] is True, str(shader_applied))
        check("shader short uniform change resolves", shader_applied["changes"][0]["property"] == "shader_parameter/roughness_value", str(shader_applied))
        check("shader texture change resolves", shader_applied["changes"][1]["property"] == "shader_parameter/albedo_tex", str(shader_applied))
        shader_after = query(engine, handle=shader_handle, properties=["roughness_value", "albedo_tex"])
        check("shader float uniform persisted", abs(float(shader_after["properties"]["roughness_value"]) - 0.15) < 1e-4, str(shader_after))
        check("shader sampler persisted", shader_after["properties"]["albedo_tex"]["path"] == "res://g17_albedo2.tres", str(shader_after))

        cleared_shader = mutate(
            engine,
            {"action": "apply", "handle": shader_handle, "operations": [{"op": "shader", "shader": ""}]},
        )["data"]
        check("shader can be cleared", cleared_shader["applied"] is True, str(cleared_shader))
        check("cleared shader is null", query(engine, handle=shader_handle)["shader"] is None)

        save_without_confirm = structured_error(
            engine,
            "material.mutate",
            {"action": "create", "type": "StandardMaterial3D", "save": True, "path": "res://g17_created.tres"},
        )
        check("create save needs confirmation", save_without_confirm.get("code") == "confirmation_required", str(save_without_confirm))
        check("create confirm request names the action", save_without_confirm.get("data", {}).get("confirm_request") == "material.mutate create save", str(save_without_confirm))

        saved = mutate(
            engine,
            {
                "action": "create",
                "type": "StandardMaterial3D",
                "properties": {"albedo_color": [0.0, 0.8, 0.4, 1.0]},
                "save": True,
                "path": "res://g17_created.tres",
            },
            confirm=True,
        )["data"]
        saved_handle = int(saved["handle"])
        check("create save applies", saved["applied"] is True, str(saved))
        check("create save marks saved", saved["saved"] is True, str(saved))
        check("create save keeps path", saved["path"] == "res://g17_created.tres", str(saved))
        check("saved file exists", (project / "g17_created.tres").is_file())
        reloaded = query(engine, path="res://g17_created.tres")
        check("saved file reloads as material", reloaded["type"] == "StandardMaterial3D", str(reloaded))
        check("saved color survives reload", color_of(reloaded["properties"]) == [0.0, 0.8, 0.4, 1.0], str(reloaded))
        check("path query returns a handle", int(reloaded["handle"]) > 0, str(reloaded))

        existing = structured_error(
            engine,
            "material.mutate",
            {"action": "create", "type": "StandardMaterial3D", "save": True, "path": "res://g17_created.tres"},
            confirm=True,
        )
        check("create refuses existing file", existing.get("code") == "precondition_failed", str(existing))

        overwritten = mutate(
            engine,
            {
                "action": "create",
                "type": "StandardMaterial3D",
                "properties": {"albedo_color": [0.9, 0.1, 0.2, 1.0]},
                "save": True,
                "path": "res://g17_created.tres",
                "overwrite": True,
            },
            confirm=True,
        )["data"]
        check("create overwrite applies", overwritten["applied"] is True, str(overwritten))
        check("create overwrite marks saved", overwritten["saved"] is True, str(overwritten))
        check("create overwrite reuses path handle", overwritten["handle"] == saved_handle, str(overwritten))
        overwritten_read = query(engine, path="res://g17_created.tres")
        check("create overwrite updates color", color_of(overwritten_read["properties"]) == [0.9, 0.1, 0.2, 1.0], str(overwritten_read))

        dry_create_save = mutate(
            engine,
            {"action": "create", "type": "StandardMaterial3D", "save": True, "path": "res://g17_dry.tres"},
            dry_run=True,
        )["data"]
        check("dry create save would write", dry_create_save["would_save"] is True, str(dry_create_save))
        check("dry create save writes nothing", not (project / "g17_dry.tres").exists(), str(dry_create_save))

        create_escape = structured_error(
            engine,
            "material.mutate",
            {"action": "create", "type": "StandardMaterial3D", "save": True, "path": "res://../g17_escape.tres"},
            confirm=True,
        )
        check("create save escape is denied", create_escape.get("code") == "path_denied", str(create_escape))

        apply_save = mutate(
            engine,
            {
                "action": "apply",
                "path": "res://g17_created.tres",
                "operations": [{"op": "set", "property": "roughness", "value": 0.55}],
                "save": True,
            },
            confirm=True,
        )["data"]
        check("apply save to same path applies", apply_save["applied"] is True, str(apply_save))
        check("apply save to same path marks saved", apply_save["saved"] is True, str(apply_save))
        check("apply save keeps same path", apply_save["path"] == "res://g17_created.tres", str(apply_save))
        reloaded_after_save = query(engine, path="res://g17_created.tres")
        check("saved roughness survives reload", abs(float(reloaded_after_save["properties"]["roughness"]) - 0.55) < 1e-4, str(reloaded_after_save["properties"]["roughness"]))

        apply_save_new = mutate(
            engine,
            {
                "action": "apply",
                "path": "res://g17_created.tres",
                "operations": [{"op": "set", "property": "metallic", "value": 0.66}],
                "save": True,
                "save_path": "res://g17_saved_as.tres",
            },
            confirm=True,
        )["data"]
        check("apply save as applies", apply_save_new["applied"] is True, str(apply_save_new))
        check("apply save as updates path", apply_save_new["path"] == "res://g17_saved_as.tres", str(apply_save_new))
        check("save as creates file", (project / "g17_saved_as.tres").is_file())
        check("save as content reloads", abs(float(query(engine, path="res://g17_saved_as.tres")["properties"]["metallic"]) - 0.66) < 1e-4)

        apply_existing = structured_error(
            engine,
            "material.mutate",
            {
                "action": "apply",
                "path": "res://g17_created.tres",
                "operations": [{"op": "set", "property": "roughness", "value": 0.33}],
                "save": True,
                "save_path": "res://g17_saved_as.tres",
            },
            confirm=True,
        )
        check("apply save as refuses existing file", apply_existing.get("code") == "precondition_failed", str(apply_existing))

        apply_bad_extension = structured_error(
            engine,
            "material.mutate",
            {
                "action": "apply",
                "path": "res://g17_created.tres",
                "operations": [{"op": "set", "property": "roughness", "value": 0.33}],
                "save": True,
                "save_path": "res://g17_bad.material",
            },
            confirm=True,
        )
        check("apply save rejects extension", apply_bad_extension.get("code") == "invalid_params", str(apply_bad_extension))

        apply_escape = structured_error(
            engine,
            "material.mutate",
            {
                "action": "apply",
                "path": "res://g17_created.tres",
                "operations": [{"op": "set", "property": "roughness", "value": 0.33}],
                "save": True,
                "save_path": "res://../g17_escape.tres",
            },
            confirm=True,
        )
        check("apply save escape is denied", apply_escape.get("code") == "path_denied", str(apply_escape))

        before_unconfirmed = float(query(engine, path="res://g17_created.tres")["properties"]["roughness"])
        unconfirmed_apply = structured_error(
            engine,
            "material.mutate",
            {
                "action": "apply",
                "path": "res://g17_created.tres",
                "operations": [{"op": "set", "property": "roughness", "value": 0.77}],
                "save": True,
            },
        )
        check("apply save needs confirmation", unconfirmed_apply.get("code") == "confirmation_required", str(unconfirmed_apply))
        check("unconfirmed apply save changes nothing", abs(float(query(engine, path="res://g17_created.tres")["properties"]["roughness"]) - before_unconfirmed) < 1e-4)

        fail_save = structured_error(
            engine,
            "material.mutate",
            {
                "action": "apply",
                "path": "res://g17_created.tres",
                "operations": [{"op": "set", "property": "metallic", "value": 0.99}],
                "save": True,
                "save_path": "res://g17_missing_dir/g17_fail.tres",
            },
            confirm=True,
        )
        check("failed save reports write_failed", fail_save.get("code") == "write_failed", str(fail_save))
        check("failed save records rollback", fail_save.get("data", {}).get("rolled_back") is True, str(fail_save))
        check("failed save restores live value", abs(float(query(engine, path="res://g17_created.tres")["properties"]["metallic"]) - 0.0) < 1e-4)

        next_material = mutate(engine, {"action": "create", "type": "StandardMaterial3D"})["data"]
        next_handle = int(next_material["handle"])
        deep = mutate(
            engine,
            {
                "action": "apply",
                "handle": handle,
                "operations": [
                    {"op": "set", "property": "next_pass", "value": next_handle},
                    {"op": "set", "property": "next_pass.roughness", "value": 0.44},
                ],
            },
        )["data"]
        check("deep next_pass applies", deep["applied"] is True, str(deep))
        deep_after = query(engine, handle=next_handle)
        check("deep next_pass leaves behind", abs(float(deep_after["properties"]["roughness"]) - 0.44) < 1e-4, str(deep_after))

        unknown_property = structured_error(
            engine,
            "material.mutate",
            {"action": "apply", "handle": handle, "operations": [{"op": "set", "property": "no_such_property", "value": 1}]},
        )
        check("unknown property is invalid_params", unknown_property.get("code") == "invalid_params", str(unknown_property))
        check("unknown property changes nothing", "rolled_back" not in unknown_property.get("data", {}), str(unknown_property))

        identity_property = structured_error(
            engine,
            "material.mutate",
            {"action": "apply", "handle": handle, "operations": [{"op": "set", "property": "resource_path", "value": "res://hijack.tres"}]},
        )
        check("identity property is rejected", identity_property.get("code") == "invalid_params", str(identity_property))

        type_mismatch = structured_error(
            engine,
            "material.mutate",
            {"action": "apply", "handle": handle, "operations": [{"op": "set", "property": "roughness", "value": "high"}]},
        )
        check("type mismatch is invalid_params", type_mismatch.get("code") == "invalid_params", str(type_mismatch))

        missing_texture = structured_error(
            engine,
            "material.mutate",
            {"action": "apply", "handle": handle, "operations": [{"op": "texture", "property": "albedo_texture", "texture": "res://missing_texture.tres"}]},
        )
        check("missing texture is not_found", missing_texture.get("code") == "not_found", str(missing_texture))

        missing_shader = structured_error(
            engine,
            "material.mutate",
            {"action": "apply", "handle": shader_handle, "operations": [{"op": "shader", "shader": "res://missing.gdshader"}]},
        )
        check("missing shader is not_found", missing_shader.get("code") == "not_found", str(missing_shader))

        shader_on_standard = structured_error(
            engine,
            "material.mutate",
            {"action": "apply", "handle": handle, "operations": [{"op": "shader", "shader": "res://g17_test.gdshader"}]},
        )
        check("shader op rejects StandardMaterial3D", shader_on_standard.get("code") == "invalid_params", str(shader_on_standard))

        bad_operation = structured_error(
            engine,
            "material.mutate",
            {"action": "apply", "handle": handle, "operations": ["set"]},
        )
        check("non-object operation is rejected", bad_operation.get("code") == "invalid_params", str(bad_operation))

        too_many_properties = structured_error(
            engine,
            "material.query",
            {"handle": handle, "properties": [f"p{i}" for i in range(257)]},
        )
        check("257 properties are too_large", too_many_properties.get("code") == "too_large", str(too_many_properties))

        bad_property_entry = structured_error(
            engine,
            "material.query",
            {"handle": handle, "properties": ["roughness", 1]},
        )
        check("non-string property entry is rejected", bad_property_entry.get("code") == "invalid_params", str(bad_property_entry))

        bad_op = structured_error(
            engine,
            "material.mutate",
            {"action": "apply", "handle": handle, "operations": [{"op": "explode"}]},
        )
        check("unknown op is invalid_params", bad_op.get("code") == "invalid_params", str(bad_op))

        bad_type = structured_error(
            engine,
            "material.mutate",
            {"action": "create", "type": "Node"},
        )
        check("non-material type is rejected", bad_type.get("code") == "invalid_params", str(bad_type))

        not_material = structured_error(engine, "material.query", {"path": "res://g17_albedo.tres"})
        check("non-material query is rejected", not_material.get("code") == "invalid_params", str(not_material))
        check("non-material query reports class", not_material.get("data", {}).get("got") == "GradientTexture2D", str(not_material))

        missing = structured_error(engine, "material.query", {"path": "res://does_not_exist.tres"})
        check("missing material is not_found", missing.get("code") == "not_found", str(missing))

        escape = structured_error(engine, "material.query", {"path": "res://../escape.tres"})
        check("escaping path is denied", escape.get("code") == "path_denied", str(escape))

        both = structured_error(engine, "material.query", {"path": "res://g17_created.tres", "handle": handle})
        check("path and handle are exclusive", both.get("code") == "invalid_params", str(both))

        released = engine.tool("resource.release", {"handle": saved_handle})["data"]
        check("resource.release releases material", released["released"] == 1, str(released))
        stale = structured_error(engine, "material.query", {"handle": saved_handle})
        check("released material handle is stale", stale.get("code") == "stale_handle", str(stale))

        no_ops = structured_error(engine, "material.mutate", {"action": "apply", "handle": handle, "operations": []})
        check("empty operations are rejected", no_ops.get("code") == "invalid_params", str(no_ops))

        too_many = structured_error(
            engine,
            "material.mutate",
            {"action": "apply", "handle": handle, "operations": [{"op": "set", "property": "roughness", "value": 0.1}] * 65},
        )
        check("65 operations are too_large", too_many.get("code") == "too_large", str(too_many))

        bad_extension = structured_error(
            engine,
            "material.mutate",
            {"action": "create", "type": "StandardMaterial3D", "save": True, "path": "res://g17_created.material"},
        )
        check("create save rejects extension", bad_extension.get("code") == "invalid_params", str(bad_extension))

        check("runtime files stay in temp", not (REPO / "tests" / "fixtures" / "g17-project" / "g17_created.tres").exists())
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"\nG17 material: {passed} passed, {failed} failed")
sys.exit(0 if failed == 0 else 1)
