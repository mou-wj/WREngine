"""Trusted scene operations. The host supplies ownership, names and persistent IDs."""
import json
import math
import engine


def number(description, minimum, maximum):
    return dict(type="number", description=description, minimum=minimum, maximum=maximum)


def vector(description, minimum, maximum):
    return dict(type="array", description=description, minItems=3, maxItems=3,
                items=dict(type="number", minimum=minimum, maximum=maximum))


def parameters(properties, *required):
    return dict(type="object", properties=properties, required=required, additionalProperties=False)


SHAPES = ("Cube", "Sphere", "Plane", "Cylinder")
LIGHTS = {
    "DirectionalLight": ("Name", "Position", "Color", "Intensity", "CastShadow", "Rotation"),
    "PointLight": ("Name", "Position", "Color", "Intensity", "CastShadow", "Range"),
    "SpotLight": ("Name", "Position", "Color", "Intensity", "CastShadow", "Range",
                  "Rotation", "InnerConeAngle", "OuterConeAngle"),
    "SkyLight": ("Name",),
}
TRANSFORM = dict(Name=dict(type="string", maxLength=160),
                 Position=vector("World XYZ in meters, +Y up.", -1e6, 1e6),
                 Rotation=vector("Euler XYZ degrees, light forward is local +X.", -3600, 3600))
SHAPE_ARGS = parameters(dict(TRANSFORM, ShapeType=dict(type="string", enum=SHAPES),
                             Scale=vector("XYZ scale, magnitudes >= 0.01.", -10000, 10000)), "ShapeType")
LIGHT_ARGS = parameters(dict(TRANSFORM, LightType=dict(type="string", enum=list(LIGHTS)),
                             Color=vector("Linear RGB.", 0, 1),
                             Intensity=number("Intensity multiplier.", 0, 10000),
                             CastShadow=dict(type="boolean", description="Enable shadows."),
                             Range=number("Point or Spot radius in meters.", 0.01, 10000),
                             InnerConeAngle=number("Spot inner half angle in degrees.", 0, 89),
                             OuterConeAngle=number("Spot outer half angle in degrees.", 1, 89)), "LightType")


def xyz(value):
    return [value.x, value.y, value.z]


def scene_info(args):
    data = engine._host_info()
    data.update(ShapeCountScope="Live built-in assets. Archived meshes count under MeshCount.",
                CoordinateSystem="Right-handed, +X right, +Y up, +Z front, light forward +X.",
                PositionUnit="meter", RotationUnit="degree", RotationOrder="Rz * Ry * Rx")
    return data


def create(args):
    shape = args.get("ShapeType")
    kind = shape or args["LightType"]
    values = {}
    if shape and any(abs(s) < 0.01 for s in args.get("Scale", ())):
        raise ValueError("Each scale magnitude must be at least 0.01")
    if not shape:
        for key in args:
            if key != "LightType" and key not in LIGHTS[kind]:
                raise ValueError(f"{key} is not supported by {kind}")

    def configure(obj):
        if "Position" in args:
            obj.set_position(*args["Position"])
        if "Rotation" in args:
            obj.set_rotation(*args["Rotation"])
        if shape:
            if "Scale" in args:
                obj.set_scale(*args["Scale"])
            values.update(ShapeType=shape, Position=xyz(obj.get_position()),
                          Rotation=xyz(obj.get_rotation()), Scale=xyz(obj.get_scale()))
            return

        values.update(LightType=kind, Enabled=obj.is_enabled())
        if kind == "SkyLight":
            return
        if "Color" in args:
            obj.set_color(*args["Color"])
        if "Intensity" in args:
            obj.set_intensity(args["Intensity"])
        if "CastShadow" in args:
            obj.set_cast_shadow(args["CastShadow"])
        if "Range" in args:
            obj.set_radius(args["Range"])
        values.update(Position=xyz(obj.get_position()), Color=xyz(obj.get_color()),
                      Intensity=obj.get_intensity(), CastShadow=obj.casts_shadow())
        if kind in ("DirectionalLight", "SpotLight"):
            values.update(Rotation=xyz(obj.get_rotation()), Direction=xyz(obj.get_direction()))
        if kind in ("PointLight", "SpotLight"):
            values["Range"] = obj.get_radius()
        if kind == "SpotLight":
            inner, outer = obj.get_cone_angles()
            if "OuterConeAngle" in args or "InnerConeAngle" in args:
                outer = args.get("OuterConeAngle", outer)
                obj.set_cone_angles(args.get("InnerConeAngle", min(inner, outer)), outer)
            values["InnerConeAngle"], values["OuterConeAngle"] = obj.get_cone_angles()

    values.update(engine._host_add(kind, args.get("Name", ""), configure))
    return values


# The same records define discoverable host operations and the entire dispatch allowlist.
OPERATIONS = {
    "GetSceneInfo": dict(Binding="Scene", Description="Read active project and node, mesh and light counts.",
                         Parameters=parameters({}), Example={}, Access="read", Execute=scene_info),
    "AddShape": dict(Binding="Scene", Description="Add one Cube, Sphere, Plane or Cylinder. Omit unspecified properties.",
                     Parameters=SHAPE_ARGS, Example=dict(ShapeType="Sphere", Position=[0, 1, 0]),
                     Access="create", Execute=create),
    "AddLight": dict(Binding="Light", Description="Add one light. Range for point/spot. Rotation for spot/directional. "
                     "Spot inner angle <= outer. One SkyLight per scene, name only.",
                     Parameters=LIGHT_ARGS, Example=dict(LightType="PointLight", Position=[0, 3, 0]),
                     SupportedParameters=LIGHTS, Access="create", Execute=create),
}


def describe_operations():
    return json.dumps({name: {k: v for k, v in spec.items() if k != "Execute"}
                       for name, spec in OPERATIONS.items()})


def validate(value, schema):
    kind = schema["type"]
    if kind == "array":
        return (isinstance(value, list) and len(value) == schema["minItems"]
                and all(validate(v, schema["items"]) for v in value))
    if kind == "number":
        return type(value) in (float, int) and math.isfinite(value) and schema["minimum"] <= value <= schema["maximum"]
    if kind == "boolean":
        return type(value) is bool
    return (isinstance(value, str) and len(value.encode()) <= schema.get("maxLength", 160)
            and ("enum" not in schema or value in schema["enum"]))


def invoke(name, payload):
    operation = OPERATIONS[name]
    args = json.loads(payload)
    schema = operation["Parameters"]
    if not set(schema["required"]).issubset(args):
        raise ValueError("Missing required argument")
    for key, value in args.items():
        if key not in schema["properties"] or not validate(value, schema["properties"][key]):
            raise ValueError(f"Invalid {name} argument: {key}")
    return json.dumps(operation["Execute"](args), allow_nan=False)
