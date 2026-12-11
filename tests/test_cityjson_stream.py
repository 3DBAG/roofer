"""Exercise the completion writer over a pipe and the CLI on a tiled dataset."""

import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def check_live_delivery(fixture):
    with subprocess.Popen(
        [fixture], stdin=subprocess.PIPE, stdout=subprocess.PIPE, encoding="utf-8"
    ) as process:
        try:
            assert json.loads(process.stdout.readline())["type"] == "CityJSON"
            ready = json.loads(process.stdout.readline())
            assert ready["id"] == "2"
            attrs = ready["CityObjects"]["2"]["attributes"]
            assert attrs["source"] == "second"
            assert attrs["rf_success"] is False
            assert attrs["rf_extrusion_mode"] == "fail"
            assert len(ready["CityObjects"]["2"]["geometry"]) == 1
            # Only now may the other building in the same tile finish.
            output, _ = process.communicate("\n", timeout=10)
            last = json.loads(output)
            assert last["id"] == "1"
            attrs = last["CityObjects"]["1"]["attributes"]
            assert attrs["source"] == "first"
            assert attrs["rf_success"] and attrs["rf_t_run"] == 7
            assert process.returncode == 0
        finally:
            process.kill()


def records(text):
    if text:
        assert text.endswith("\n")
    return [json.loads(line) for line in text.splitlines()]


def wall_surfaces(features):
    return [
        surface
        for feature in features
        for obj in feature["CityObjects"].values()
        for geometry in obj.get("geometry", [])
        for surface in geometry.get("semantics", {}).get("surfaces", [])
        if surface["type"] == "WallSurface"
    ]


def check_multipart_ids(run, data, work):
    source = json.loads((data / "bag/panden.geojson").read_text(encoding="utf-8"))
    first, second, single, *_ = source["features"]
    fields = {
        "text_id": ("multipart", "single"),
        "big_id": (9007199254740991, 9007199254740990),
        "real_id": (168093.123456789, 168094.25),
    }
    for parts, index in (((first, second), 0), ((single,), 1)):
        feature = parts[0]
        feature.pop("bbox", None)
        feature["geometry"] = {
            "type": "MultiPolygon",
            "coordinates": [part["geometry"]["coordinates"] for part in parts],
        }
        feature["properties"] = {field: values[index] for field, values in fields.items()}
    source["features"] = [first, single]
    footprints = work / "multipart.geojson"
    footprints.write_text(json.dumps(source), encoding="utf-8")

    underpasses = json.loads((data / "underpasses.geojson").read_text(encoding="utf-8"))
    for feature in underpasses["features"]:
        feature["properties"]["big_id"] = fields["big_id"][0]
    underpass_path = work / "multipart-underpasses.geojson"
    underpass_path.write_text(json.dumps(underpasses), encoding="utf-8")

    for field, (multipart, singleton) in fields.items():
        base, single_id = (f"{value:.6f}" if isinstance(value, float) else str(value)
                           for value in (multipart, singleton))
        expected = {f"{base}-0": multipart, f"{base}-1": multipart, single_id: singleton}
        args = ("--id-attribute", field, "--no-tiling", data / "ahn5/points.laz", footprints)
        if field == "big_id":
            output = work / "multipart-split"
            run(*args, "--split-cjseq", "--crop-output", "--underpass-source", underpass_path,
                "--underpass-id-attribute", field, output)
            features = []
            for path in output.glob("objects/*/reconstruct/*.city.jsonl"):
                feature = json.loads(path.read_text(encoding="utf-8"))
                bid = feature["id"]
                assert path.name == f"{bid}.city.jsonl"
                assert (output / "objects" / bid / "crop" / f"{bid}.gpkg").is_file()
                features.append(feature)
        else:
            _, *features = records(run(*args, "-").stdout)

        assert sorted(feature["id"] for feature in features) == sorted(expected)
        object_ids = set()
        for feature in features:
            bid = feature["id"]
            objects = feature["CityObjects"]
            assert not object_ids.intersection(objects)
            object_ids.update(objects)
            attrs = objects[bid]["attributes"]
            assert attrs[field] == expected[bid]
            assert type(attrs[field]) is type(expected[bid])
            if field == "big_id":
                assert attrs["rf_has_underpass"] == (bid != single_id)


def check_cli(roofer, data, work):
    points = data / "ahn5/points.laz"
    footprints = data / "bag/panden.geojson"
    config = work / "stream.toml"
    # A legacy key exercises warnings emitted before the destination is resolved.
    config.write_text(f'''split-cjseq = false
[input]
polygon-source = {json.dumps(str(footprints))}
id-attribute = "identificatie"
[[input.pointclouds]]
name = "AHN5"
source = [{json.dumps(str(points))}]
force_lod11 = true
[output]
output-directory = "-"
tiling = true
tilesize = [30, 30]
terrain = true
[output.attributes]
on_footprint_edge = "op_bag_lijnstuk"
''')

    def run(*args, success=True):
        result = subprocess.run([roofer, "-j", "4", "--loglevel", "debug", *args],
                                cwd=work, capture_output=True, encoding="utf-8", timeout=30)
        assert (result.returncode == 0) == success, result.stderr
        return result

    name, version, revision = run("--version").stdout.strip().split(maxsplit=2)
    generator = {"name": name, "version": version, "gitHash": revision[1:-1]}

    stream = run("-c", config)
    assert "deprecated" in stream.stderr and "[reconstructor]" in stream.stderr
    header, *features = records(stream.stdout)
    assert header["type"] == "CityJSON" and not header["vertices"]
    assert header["CityObjects"] == {}
    assert "geographicalExtent" not in header["metadata"]
    assert "referenceSystem" in header["metadata"]
    assert header["metadata"]["generator"] == generator
    assert all(f["type"] == "CityJSONFeature" for f in features)
    by_id = {feature["id"]: feature for feature in features}
    assert len(by_id) == len(features)
    inputs = json.loads(footprints.read_text(encoding="utf-8"))["features"]
    input_ids = {f["properties"]["identificatie"] for f in inputs}
    assert {key for key in by_id if not key.startswith("terrain-")} == input_ids

    directory = work / "tiles"
    run("-c", config, directory)
    files = list(directory.glob("*.city.jsonl"))
    assert len(files) > 1
    expected_ids = set()
    transforms = set()
    for path in files:
        tile_header, *tile_features = records(path.read_text(encoding="utf-8"))
        assert tile_header["metadata"]["generator"] == generator
        transforms.add(tuple(tile_header["transform"]["translate"]))
        terrain = [f for f in tile_features if f["id"].startswith("terrain-")]
        assert len(terrain) == 1
        for feature in tile_features:
            feature_id = feature["id"]
            assert feature_id not in expected_ids
            expected_ids.add(feature_id)
            streamed = by_id[feature_id]
            for obj in (feature, streamed):
                obj["CityObjects"][feature_id]["attributes"].pop("rf_t_run", None)
            assert feature["CityObjects"] == streamed["CityObjects"]
            assert len(feature["vertices"]) == len(streamed["vertices"])
            for local, shared in zip(feature["vertices"], streamed["vertices"]):
                for axis in range(3):
                    scale = header["transform"]["scale"][axis]
                    a = local[axis] * scale + tile_header["transform"]["translate"][axis]
                    b = shared[axis] * scale + header["transform"]["translate"][axis]
                    # Each transform truncates independently, possibly on opposite sides of zero.
                    assert abs(a - b) <= 2 * scale + 1e-9, (a, b)
    assert len(transforms) > 1 and expected_ids == set(by_id)

    split = work / "split"
    run("-c", config, "--no-tiling", "--no-terrain", "--split-cjseq", split)
    split_header = json.loads((split / "metadata.json").read_text(encoding="utf-8"))
    assert split_header["type"] == "CityJSON"
    assert split_header["metadata"]["generator"] == generator
    split_features = [json.loads(path.read_text(encoding="utf-8"))
                      for path in split.rglob("*.city.jsonl")]
    assert len(split_features) == len(input_ids)
    assert {f["id"] for f in split_features} == input_ids
    for output_features in (features, split_features):
        walls = wall_surfaces(output_features)
        assert walls and all(isinstance(wall.get("op_bag_lijnstuk"), bool) for wall in walls)
        assert all("rf_on_footprint_edge" not in wall for wall in walls)

    check_multipart_ids(run, data, work)

    explicit = run("-c", config, "--cj-translate", "0", "0", "0", "--omit-metadata",
                   "--attribute-rename", "on_footprint_edge", "-")
    rows = records(explicit.stdout)
    assert all(row["type"] == "CityJSONFeature" for row in rows)
    assert any(v[1] > 2**31 for row in rows for v in row["vertices"])
    walls = wall_surfaces(rows)
    assert walls and all(wall == {"type": "WallSurface"} for wall in walls)
    empty = records(run("--filter", "1 = 0", points, footprints, "-").stdout)
    assert len(empty) == 1 and empty[0]["transform"]["translate"] == [0, 0, 0]
    assert not run("-c", config, "--omit-metadata", "--filter", "1 = 0").stdout
    duplicate = run("-c", config, "--yoc-attribute", "identificatie", success=False)
    assert not duplicate.stdout
    assert "id-attribute and yoc-attribute must name different columns" in duplicate.stderr
    for option in ("--split-cjseq", "--crop-only", "--crop-output", "--crop-output-all",
                   "--crop-rasters", "--index"):
        rejected = run(option, points, footprints, "-", success=False)
        assert not rejected.stdout and "require an output directory" in rejected.stderr
    assert not (work / "-").exists()
    overflow = run("-c", config, "--cj-scale", "1e-20", "1e-20", "1e-20",
                   "--cj-translate", "0", "0", "0", success=False)
    assert "64-bit" in overflow.stderr and len(records(overflow.stdout)) == 1

    # Shift the footprints outside the point cloud and give the tile a nonzero Z offset.
    moved = json.loads(footprints.read_text(encoding="utf-8"))
    for feature in moved["features"]:
        feature.pop("bbox", None)
        feature["properties"].update(test_ground=-2.25, test_roof=20.25)
        feature["geometry"]["coordinates"] = [
            [[x + 1000, y, 112.75] for x, y in ring]
            for ring in feature["geometry"]["coordinates"]]
    outside = work / "outside.geojson"
    outside.write_text(json.dumps(moved), encoding="utf-8")
    outside_config = work / "outside.toml"
    ground_args = ("--h-terrain-strategy", "user", "--h-terrain-attribute", "test_ground")
    roof_args = ("--h-roof-attribute", "test_roof")
    for force_lod11, args, expected_mode in (
        (True, roof_args, "skip"),
        (True, ground_args, "skip"),
        (False, ground_args + roof_args, "lod11_fallback"),
        (True, ground_args + roof_args, "lod11_fallback"),
    ):
        outside_config.write_text(f'''[input]
polygon-source = {json.dumps(str(outside))}
id-attribute = "identificatie"
[[input.pointclouds]]
name = "AHN5"
source = [{json.dumps(str(points))}]
force_lod11 = {json.dumps(force_lod11)}
[crop]
clear-insufficient = false
[output]
output-directory = "-"
''')
        _, *uncovered = records(run("-c", outside_config, *args).stdout)
        assert {feature["id"] for feature in uncovered} == input_ids
        for feature in uncovered:
            objects = feature["CityObjects"]
            attributes = objects[feature["id"]]["attributes"]
            assert attributes["rf_extrusion_mode"] == expected_mode
            assert all(attributes[f"rf_h_roof_{stat}"] is None
                       for stat in ("50p", "70p", "min", "max"))
            has_solid = any(obj["type"] == "BuildingPart" and obj["geometry"]
                            for obj in objects.values())
            assert has_solid == (expected_mode == "lod11_fallback")
            if not force_lod11:
                assert attributes["rf_roof_type"] == "no points"

    # Close the read end before the header to avoid a race with a fast producer.
    # An inherited, ignored SIGPIPE also exercises the write-error path on Unix.
    reader, writer = os.pipe()
    os.close(reader)
    with os.fdopen(writer, "wb") as broken_pipe:
        result = subprocess.run([roofer, "-j", "2", "-c", config, "--trace-interval", "120", "-"],
                                cwd=work, stdout=broken_pipe, stderr=subprocess.PIPE,
                                timeout=10, restore_signals=False)
    assert result.returncode != 0 and b"Failed to stream CityJSON" in result.stderr


def check_no_geometry(roofer, work):
    # Ground points under an 8 m by 4 m footprint and a flat roof 3 m up along its last metre.
    # The footprint stays one face and the arrangement optimiser labels it as ground.
    origin, scale = (85000.0, 445000.0), 0.001
    points = [(x / 2 + 0.25, y / 2 + 0.25, 0.0, 2) for x in range(16) for y in range(8)]
    points += [(x / 4 + 0.125, y / 4 + 3.125, 3.0, 6) for x in range(32) for y in range(4)]
    xs, ys, zs = (sorted(p[axis] for p in points) for axis in range(3))
    # A LAS 1.2 file with point format 0: a 227 byte header, then 20 bytes per point.
    las = struct.pack("<4sHH16sBB32s32sHHHIIBHI5I3d3d6d", b"LASF", 0, 0, b"", 1, 2, b"", b"",
                      0, 0, 227, 227, 0, 0, 20, len(points), len(points), 0, 0, 0, 0,
                      scale, scale, scale, *origin, 0.0, origin[0] + xs[-1], origin[0] + xs[0],
                      origin[1] + ys[-1], origin[1] + ys[0], zs[-1], zs[0])
    for x, y, z, classification in points:
        las += struct.pack("<3iHBBbBH", round(x / scale), round(y / scale), round(z / scale),
                           0, 9, classification, 0, 0, 0)
    (work / "canopy.las").write_bytes(las)
    x0, y0 = origin
    ring = [[x0, y0], [x0 + 8, y0], [x0 + 8, y0 + 4], [x0, y0 + 4], [x0, y0]]
    (work / "canopy.geojson").write_text(json.dumps({"type": "FeatureCollection", "features": [
        {"type": "Feature", "properties": {"id": "canopy"},
         "geometry": {"type": "Polygon", "coordinates": [ring]}}]}), encoding="utf-8")
    config = work / "canopy.toml"
    config.write_text('''[input]
polygon-source = "canopy.geojson"
id-attribute = "id"
srs = "EPSG:28992"
[[input.pointclouds]]
name = "canopy"
source = ["canopy.las"]
[reconstruction]
lod12 = true
lod13 = true
lod22 = true
[output]
output-directory = "-"
''')
    result = subprocess.run([roofer, "-c", config], cwd=work, capture_output=True,
                            encoding="utf-8", timeout=30)
    assert result.returncode == 0, result.stderr
    _, feature = records(result.stdout)
    # Only the Building itself: no BuildingPart with geometry.
    assert list(feature["CityObjects"]) == ["canopy"]
    attributes = feature["CityObjects"]["canopy"]["attributes"]
    assert attributes["rf_roof_planes"] == 1, attributes
    assert attributes["rf_extrusion_mode"] == "skip", attributes
    for lod in ("12", "13", "22"):
        assert attributes[f"rf_rmse_lod{lod}"] is None, attributes
        assert attributes[f"rf_volume_lod{lod}"] is None, attributes


if __name__ == "__main__":
    executable, fixture, input_dir = map(Path, sys.argv[1:])
    check_live_delivery(fixture)
    with tempfile.TemporaryDirectory() as tmp:
        check_cli(executable, input_dir, Path(tmp))
        check_no_geometry(executable, Path(tmp))
