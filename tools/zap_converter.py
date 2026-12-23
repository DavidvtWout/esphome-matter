import argparse
import json
import re
import sys
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any
from xml.etree import ElementTree

_DATA_MODEL_PATH = (
    Path(__file__).resolve().parent.parent / "components" / "matter" / "data_model"
)
# All of these are not supported by esp-matter as of Matter 1.6
EXCLUDED_DEVICE_TYPES = {
    "all_clusters_app_server_example",
    "ambient_context_sensor",
    "basic_video_player",
    "camera_controller",
    "casting_video_client",
    "casting_video_player",
    "content_app",
    "door_lock_controller",
    "electrical_circuit_breaker",
    "electrical_distribution_enclosure",
    "floodlight_camera",
    "humidifier_dehumidifier",
    "intercom",
    "joint_fabric_administrator",
    "meter_reference_point",
    "network_infrastructure_manager",
    "on_off_sensor",
    "orphan_clusters",
    "proximity_ranger",
    "snapshot_camera",
    "speaker",
    "video_remote_control",
    "window_covering_controller",
}
EXCLUDED_CLUSTERS = {
    # Unsupported by esp-matter as of Matter 1.6:
    "account_login",
    "ambient_context_sensing",
    "application_launcher",
    "audio_output",
    "ballast_configuration",
    "channel",
    "content_app_observer",
    "content_control",
    "content_launcher",
    "dishwasher_alarm",
    "dishwasher_mode",
    "dynamic_lighting",
    "fault_injection",
    "joint_fabric_administrator",
    "joint_fabric_datastore",
    "low_power",
    "media_input",
    "media_playback",
    "messages",
    "oven_cavity_operational_state",
    "oven_mode",
    "power_source_configuration",
    "proxy_configuration",
    "proxy_discovery",
    "proxy_valid",
    "pulse_width_modulation",
    "refrigerator_and_temperature_controlled_cabinet_mode",
    "sample_mei",
    "target_navigator",
    "temperature_controlled_cabinet_topology",
    "unit_testing",
    "wakeon_lan",
    "water_tank_level_monitoring",
    # Will be added in Matter 1.7:
    "ambient_sensing_union",
    "av_analysis",
    "electrical_alarm",
    "electrical_distribution",
    "electrical_protection_alarm",
    "humidistat",
    "network_identity_management",
    "proximity_ranging",
    "smoke_concentration_measurement",
}

sys.path.insert(0, str(_DATA_MODEL_PATH))
try:
    from conformance import Choice, Conformance
finally:
    sys.path.pop(0)


def snake_case(name: str) -> str:
    name = name.replace(" ", "_").replace("-", "_").replace("/", "_")
    return name.lower()


def camel_case_to_snake_case(name: str) -> str:
    name = re.sub(r"(.)([A-Z][a-z]+)", r"\1_\2", name)
    name = re.sub(r"([a-z0-9])([A-Z])", r"\1_\2", name)
    return name.lower()


def camel_case(name: str) -> str:
    return name.replace("/", "").replace(" ", "").replace("-", "")


def cluster_key(name: str) -> str:
    return camel_case_to_snake_case(camel_case(name))


def filter_none(data: dict) -> dict:
    return {k: v for k, v in data.items() if v is not None}


def filter_empty(data: dict) -> dict:
    return {k: v for k, v in data.items() if v}


def format_counter(data: dict[str, int]) -> str:
    return " ".join(
        f"{key}:{count}"
        for key, count in sorted(data.items(), key=lambda x: x[1], reverse=True)
    )


CONFORMANCE_TYPES = {
    "deprecateConform": "deprecated",
    "describedConform": "described",
    "disallowConform": "disallowed",
    "mandatoryConform": "mandatory",
    "optionalConform": "optional",
    "otherwiseConform": "otherwise",
    "provisionalConform": "provisional",
}
CONFORMANCE_TERMS = {
    "andTerm": "and",
    "orTerm": "or",
    "notTerm": "not",
    "greaterTerm": "greater",
    "greaterOrEqualTerm": "greater_or_equal",
}
CONFORMANCE_REFERENCES = {
    "attribute",
    "command",
    "condition",
    "feature",
    "revision",
}


def _conformance_scalar(value: str) -> str | int | bool:
    if value == "true":
        return True
    if value == "false":
        return False
    try:
        return int(value, 0)
    except ValueError:
        return value


def _parse_conformance_node(elem, context: str) -> dict | None:
    if elem.tag in CONFORMANCE_REFERENCES:
        attribute = "value" if elem.tag == "revision" else "name"
        value = elem.get(attribute)
        if value is None or list(elem):
            print(
                f"WARNING: Unsupported conformance reference in {context}: {elem.tag}"
            )
            return None
        return {elem.tag: _conformance_scalar(value)}

    if elem.tag == "literal":
        value = elem.get("value")
        if value is None or list(elem):
            print(f"WARNING: Unsupported conformance literal in {context}")
            return None
        return {"literal": _conformance_scalar(value)}

    if elem.tag in CONFORMANCE_TERMS:
        children = []
        for child in elem:
            parsed = _parse_conformance_node(child, context)
            if parsed is None:
                return None
            children.append(parsed)
        operator = CONFORMANCE_TERMS[elem.tag]
        expected_children = (
            1
            if operator == "not"
            else 2
            if operator
            in (
                "greater",
                "greater_or_equal",
            )
            else None
        )
        if not children or (
            expected_children is not None and len(children) != expected_children
        ):
            print(
                f"WARNING: Unsupported {elem.tag} child count in {context}: "
                f"{len(children)}"
            )
            return None
        return {operator: children[0] if operator == "not" else children}

    if elem.tag in CONFORMANCE_TYPES:
        children = []
        for child in elem:
            parsed = _parse_conformance_node(child, context)
            if parsed is None:
                return None
            children.append(parsed)
        rule_type = CONFORMANCE_TYPES[elem.tag]
        attributes = {
            key: _conformance_scalar(value) for key, value in elem.attrib.items()
        }
        if rule_type == "otherwise":
            if attributes or not children:
                print(f"WARNING: Unsupported otherwiseConform in {context}")
                return None
            return {rule_type: children}
        if len(children) > 1:
            print(f"WARNING: Unsupported {elem.tag} child count in {context}")
            return None
        if attributes:
            if children:
                attributes["term"] = children[0]
            return {rule_type: attributes}
        return {rule_type: children[0] if children else True}

    print(f"WARNING: Unsupported conformance element in {context}: {elem.tag}")
    return None


def parse_conformance(elem, context: str) -> dict | None:
    conform_elements = [child for child in elem if child.tag.endswith("Conform")]
    bare_terms = [
        child
        for child in elem
        if child.tag in CONFORMANCE_TERMS
        or child.tag in CONFORMANCE_REFERENCES
        or child.tag == "literal"
    ]
    for bare_term in bare_terms:
        print(
            f"WARNING: Unsupported top-level conformance term in {context}: "
            f"{bare_term.tag}"
        )
    if not conform_elements:
        return None
    rules = []
    for conform_elem in conform_elements:
        parsed = _parse_conformance_node(conform_elem, context)
        if parsed is None:
            return None
        rules.append(parsed)
    return rules[0] if len(rules) == 1 else {"all": rules}


# Also used for bitmaps
@dataclass
class Enum:
    name: str  # CamelCase
    type: str  # e.g.: enum8
    cluster_code: int | None = None
    items: dict[str, int] = field(default_factory=dict)


@dataclass
class Attribute:
    code: int
    side: str  # clent, server, either
    type: str
    define: str
    name: str | None = None  # CamelCase
    min: int | None = None
    max: int | None = None
    is_nullable: bool = False
    writable: bool = False
    optional: bool = False
    default: Any | None = None
    length: int | None = None
    conformance: dict | None = None
    # entryType
    # apiMaturity
    # minLength


@dataclass
class CommandArg:
    id: int  # Also named fieldId on some args...
    name: str  # CamelCase
    type: str
    min: int | None = None
    max: int | None = None
    default: int | None = None
    is_nullable: bool = False
    optional: bool = False
    array: bool = False
    length: int | None = None
    min_length: int | None = None
    conformance: dict | None = None
    # apiMaturity


@dataclass
class Struct:
    name: str  # CamelCase
    fabric_scoped = bool = False
    cluster_code: int | None = None
    items: list[CommandArg] = field(default_factory=list)


@dataclass
class Command:
    source: str  # client, server
    code: int
    name: str  # CamelCase
    optional: bool = False
    # response
    # disableDefaultResponse
    # cli
    # isFabricScoped
    # apiMaturity
    # mustUseTimedInvoke
    description: str | None = None
    args: list[CommandArg] = field(default_factory=list)
    conformance: dict | None = None


@dataclass
class Event:
    code: int
    name: str  # CamelCase
    priority: str
    api_maturity: str | None = None
    description: str | None = None
    fields: list[CommandArg] = field(default_factory=list)
    conformance: dict | None = None


@dataclass
class Feature:
    bit: int
    code: str
    name: str
    summary: str | None = None
    conformance: dict | None = None


@dataclass
class Cluster:
    id: int
    name: str  # CamelCase
    description: str
    revision: int | None = None
    features: list[Feature] = field(default_factory=list)
    attributes: list[Attribute] = field(default_factory=list)
    commands: list[Command] = field(default_factory=list)
    events: list[Event] = field(default_factory=list)


@dataclass
class DeviceCluster:
    """As defined on deviceType. Refers to a cluster element (see Cluster dataclass)."""

    name: str
    client: bool
    server: bool
    client_locked: bool
    server_locked: bool
    features: dict[str, dict]
    required_attributes: list
    required_commands: list


@dataclass
class DeviceType:
    name: str
    device_id: int
    revision: int | None = None
    clusters: list[DeviceCluster] = field(default_factory=list)


# globals for ease of use
attribute_attrs = defaultdict(int)
attribute_types = defaultdict(int)
command_attrs = defaultdict(int)
command_arg_attrs = defaultdict(int)
event_attrs = defaultdict(int)
event_field_attrs = defaultdict(int)


def parse_device_type_elem(elem) -> DeviceType:
    name = snake_case(elem.findtext("typeName"))

    device_clusters = []
    for cluster_elem in elem.findall("./clusters/include"):
        features = {}
        for feature_elem in cluster_elem.findall("./features/feature"):
            feature_code = feature_elem.attrib["code"]
            context = (
                f"device type {name}.{cluster_elem.attrib['cluster']}.{feature_code}"
            )
            conform_elements = list(feature_elem)
            if not conform_elements:
                # Assuming no conform means mandatory, but I'm not entire sure...
                # Seems to apply mostly to irrelevant device types anyway.
                features[feature_code] = {"conformance": {"mandatory": True}}
                continue

            conformance = parse_conformance(feature_elem, context)
            if conformance is not None:
                features[feature_code] = {"conformance": conformance}

        cluster = DeviceCluster(
            name=cluster_elem.attrib["cluster"],
            client=cluster_elem.get("client") == "true",
            server=cluster_elem.get("server") == "true",
            client_locked=cluster_elem.get("clientLocked") == "true",
            server_locked=cluster_elem.get("serverLocked") == "true",
            features=features,
            required_attributes=[
                e.text for e in cluster_elem.findall("./requireAttribute")
            ],  # Refers to "define" attr in cluster attributes
            required_commands=[
                e.text for e in cluster_elem.findall("./requireCommand")
            ],  # CamelCase command names
        )
        device_clusters.append(cluster)

    device_type = DeviceType(
        device_id=int(elem.findtext("deviceId"), 0),
        name=name,
        clusters=device_clusters,
    )
    if revision_text := elem.findtext("revision"):
        device_type.revision = int(revision_text)
    return device_type


def parse_field_elem(
    elem, attrs_counter=None, context: str | None = None
) -> CommandArg:
    if attrs_counter is not None:
        for key in elem.attrib:
            attrs_counter[key] += 1
    id_ = int(v, 0) if (v := elem.get("id")) else None
    if id_ is None:
        id_ = int(v, 0) if (v := elem.get("fieldId")) else None

    # Translate Matter bullshit types to actual types. We can't deduce meaningful information from
    # these types anyway because Matter is very inconsistant in naming types...
    arg_type = elem.get("type")
    arg_type = {
        "power_mw": "int64s",
        "amperage_ma": "int64s",
        "voltage_mv": "int64s",
        "percent": "int8u",
        "percent100ths": "int16u",
        "epoch_us": "int64u",
        "epoch_s": "int32u",
        "posix_ms": "int64u",
        "systime_us": "int64u",
        "systime_ms": "int64u",
        "elapsed_s": "int32u",
        "temperature": "int16s",
        "status": "int8u",
        "group_id": "int16u",
        "endpoint_no": "int16u",
        "vendor_id": "int16u",
        "fabric_idx": "int8u",
        "attrib_id": "int32u",
        "node_id": "int64u",
    }.get(arg_type.lower(), arg_type)

    return CommandArg(
        id=id_,
        name=elem.get("name"),
        type=arg_type,
        min=int(v, 0) if (v := elem.get("min")) else None,
        max=int(v, 0) if (v := elem.get("max")) else None,
        optional=elem.get("optional") == "true",
        default=elem.get("default"),
        is_nullable=elem.get("isNullable") == "true",
        array=elem.get("array") == "true",
        length=int(v, 0) if (v := elem.get("length")) else None,
        min_length=int(v, 0) if (v := elem.get("minLength")) else None,
        conformance=parse_conformance(
            elem, context or f"{elem.tag} {elem.get('name', '<unnamed>')}"
        ),
    )


def parse_cluster_elem(elem) -> Cluster:
    cluster = Cluster(
        id=int(elem.findtext("code"), 0),
        name=elem.findtext("name"),
        description=elem.findtext("description"),
    )
    if (rev_elem := elem.find('globalAttribute[@code="0xFFFD"]')) is not None:
        cluster.revision = int(rev_elem.attrib["value"])

    features: list[Feature] = []
    for feature_elem in elem.findall("./features/feature"):
        feature = Feature(
            bit=int(feature_elem.get("bit"), 0),
            code=feature_elem.get("code"),
            name=feature_elem.get("name"),
            summary=feature_elem.get("summary"),
            conformance=parse_conformance(
                feature_elem,
                f"cluster {cluster.name} feature {feature_elem.get('code')}",
            ),
        )
        features.append(feature)
    cluster.features = features

    attributes: list[Attribute] = []
    for attribute_elem in elem.findall("./attribute"):
        attribute_types[attribute_elem.attrib["type"]] += 1
        for key in attribute_elem.attrib:
            attribute_attrs[key] += 1

        attribute = Attribute(
            code=int(attribute_elem.get("code"), 0),
            name=attribute_elem.get("name"),  # Somehow name is optional...
            side=attribute_elem.get("side"),
            type=attribute_elem.get("type"),
            define=attribute_elem.get("define"),
            conformance=parse_conformance(
                attribute_elem,
                f"cluster {cluster.name} attribute {attribute_elem.get('name')}",
            ),
        )
        attribute.min = int(v, 0) if (v := attribute_elem.get("min")) else None
        attribute.max = int(v, 0) if (v := attribute_elem.get("max")) else None
        attribute.is_nullable = attribute_elem.get("isNullable") == "true"
        attribute.writable = attribute_elem.get("writable") == "true"
        attribute.optional = attribute_elem.get("optional") == "true"
        attribute.default = attribute_elem.get("default")
        attribute.length = int(v, 0) if (v := attribute_elem.get("length")) else None

        attributes.append(attribute)
    cluster.attributes = attributes

    commands = []
    for command_elem in elem.findall("./command"):
        for key in command_elem.attrib:
            command_attrs[key] += 1

        args = []
        for arg_elem in command_elem.findall("./arg"):
            args.append(
                parse_field_elem(
                    arg_elem,
                    command_arg_attrs,
                    f"cluster {cluster.name} command {command_elem.get('name')} "
                    f"argument {arg_elem.get('name')}",
                )
            )

        commands.append(
            Command(
                source=command_elem.get("source"),
                code=int(command_elem.get("code"), 0),
                name=command_elem.get("name"),
                description=command_elem.findtext("description").strip(),
                args=args,
                conformance=parse_conformance(
                    command_elem,
                    f"cluster {cluster.name} command {command_elem.get('name')}",
                ),
            )
        )
    cluster.commands = commands

    events = []
    for event_elem in elem.findall("./event"):
        for key in event_elem.attrib:
            event_attrs[key] += 1
        events.append(
            Event(
                code=int(event_elem.get("code"), 0),
                name=event_elem.get("name"),
                priority=event_elem.get("priority", "info"),
                api_maturity=event_elem.get("apiMaturity"),
                description=(
                    description.strip()
                    if (description := event_elem.findtext("description"))
                    else None
                ),
                fields=[
                    parse_field_elem(
                        field_elem,
                        event_field_attrs,
                        f"cluster {cluster.name} event {event_elem.get('name')} "
                        f"field {field_elem.get('name')}",
                    )
                    for field_elem in event_elem.findall("./field")
                ],
                conformance=parse_conformance(
                    event_elem,
                    f"cluster {cluster.name} event {event_elem.get('name')}",
                ),
            )
        )
    cluster.events = events

    return cluster


def parse_enum_elem(elem) -> Enum:
    enum = Enum(name=elem.get("name"), type=elem.get("type"))
    cluster_elem = elem.find("./cluster")
    if cluster_elem is not None:
        enum.cluster_code = int(cluster_elem.get("code"), 0)
    for item_elem in elem.findall("./item"):
        value_str = item_elem.get("value")
        if "x" not in value_str:
            # Fucking window-cover.xml not adhering to the standard...
            value_str = value_str.lstrip("0")
            if value_str == "":
                value_str = "0"
        enum.items[item_elem.get("name")] = int(value_str, 0)
    return enum


def parse_bitmap_elem(elem) -> Enum:
    bitmap = Enum(name=elem.get("name"), type=elem.get("type"))
    cluster_elem = elem.find("./cluster")
    if cluster_elem is not None:
        bitmap.cluster_code = int(cluster_elem.get("code"), 0)
    for field_item in elem.findall("./field"):
        bitmap.items[field_item.get("name")] = int(field_item.get("mask"), 0)
    return bitmap


def parse_struct_elem(elem) -> Struct:
    struct = Struct(name=elem.get("name"))
    cluster_elem = elem.find("./cluster")
    if cluster_elem is not None:
        struct.cluster_code = int(cluster_elem.get("code"), 0)
    for item_elem in elem.findall("./item"):
        struct.items.append(
            parse_field_elem(
                item_elem,
                context=f"struct {struct.name} item {item_elem.get('name')}",
            )
        )
    return struct


def parse_data_model(
    data_model_dir: Path,
) -> tuple[list[DeviceType], list, list, list, list]:
    device_types = []
    clusters = []
    enums = []
    bitmaps = []
    structs = []

    for xml_file in data_model_dir.glob("*.xml"):
        root = ElementTree.parse(xml_file).getroot()

        for elem in root.findall("./deviceType"):
            if device_type := parse_device_type_elem(elem):
                device_types.append(device_type)

        for elem in root.findall("./cluster"):
            clusters.append(parse_cluster_elem(elem))

        # Also includes the global enums.
        for elem in root.findall("./enum"):
            enums.append(parse_enum_elem(elem))
        for elem in root.findall("./bitmap"):
            bitmaps.append(parse_bitmap_elem(elem))
        for elem in root.findall("./struct"):
            structs.append(parse_struct_elem(elem))

    print("attribute attrs:   ", format_counter(attribute_attrs))
    # print("attribute types:   ", format_counter(attribute_types))
    print("command attrs:     ", format_counter(command_attrs))
    print("command arg attrs: ", format_counter(command_arg_attrs))
    print("event attrs:       ", format_counter(event_attrs))
    print("event field attrs: ", format_counter(event_field_attrs))

    return device_types, clusters, enums, bitmaps, structs


class FieldResolver:
    """Resolve ZAP field types shared by commands, events, and structs."""

    def __init__(self, enums: list[Enum], bitmaps: list[Enum], structs: list[Struct]):
        self.global_enums = {}
        self.cluster_enums = defaultdict(dict)
        for enum in enums:
            target = (
                self.cluster_enums[enum.cluster_code]
                if enum.cluster_code is not None
                else self.global_enums
            )
            target[enum.name] = enum

        self.cluster_bitmaps = defaultdict(dict)
        for bitmap in bitmaps:
            if bitmap.cluster_code is not None:
                self.cluster_bitmaps[bitmap.cluster_code][bitmap.name] = bitmap

        self.global_structs = {}
        self.cluster_structs = defaultdict(dict)
        for struct in structs:
            target = (
                self.cluster_structs[struct.cluster_code]
                if struct.cluster_code is not None
                else self.global_structs
            )
            target[struct.name] = struct

    def resolve(self, cluster_id: int, item: CommandArg) -> dict:
        item_type = item.type
        enum = self.cluster_enums.get(cluster_id, {}).get(item_type)
        if not enum:
            enum = self.global_enums.get(item_type)
        enum_values = None
        if enum:
            item_type = enum.type
            enum_values = {
                camel_case_to_snake_case(name): value
                for name, value in enum.items.items()
            }

        bitmap_masks = None
        bitmap = self.cluster_bitmaps.get(cluster_id, {}).get(item_type)
        if bitmap is not None:
            item_type = bitmap.type
            bitmap_masks = {
                camel_case_to_snake_case(name): value
                for name, value in bitmap.items.items()
            }

        struct = self.cluster_structs.get(cluster_id, {}).get(item_type)
        if not struct:
            struct = self.global_structs.get(item_type)
        struct_values = None
        if struct:
            item_type = "struct"
            struct_values = [self.resolve(cluster_id, field) for field in struct.items]

        return filter_none(
            {
                "id": item.id,
                "name": item.name,
                "type": item_type.lower(),
                "min": item.min,
                "max": item.max,
                "default": item.default,
                "optional": True if item.optional else None,
                "nullable": True if item.is_nullable else None,
                "array": True if item.array else None,
                "length": item.length,
                "min_length": item.min_length,
                "enum_values": enum_values,
                "bitmap_masks": bitmap_masks,
                "struct": struct_values,
                "conformance": item.conformance,
            }
        )


def post_process_commands(clusters: list[Cluster], resolver: FieldResolver) -> dict:
    commands = {}
    for cluster in sorted(clusters, key=lambda c: c.id):
        cluster_name = camel_case(cluster.name)
        if cluster.commands:
            commands[cluster_name] = {}
        for command in sorted(cluster.commands, key=lambda c: c.code):
            if command.source != "client":
                continue
            args = []
            for arg in command.args:
                args.append(resolver.resolve(cluster.id, arg))
            # Some command args don't set an id at all...
            for i, arg in enumerate(args):
                if arg.get("id") is None:
                    arg["id"] = i
            commands[cluster_name][command.name] = filter_none(
                {
                    "id": command.code,
                    "args": args,
                    "conformance": command.conformance,
                }
            )

    return commands


def post_process_events(clusters: list[Cluster], resolver: FieldResolver) -> dict:
    events = {}
    for cluster in sorted(clusters, key=lambda c: c.id):
        cluster_events = {}
        for event in sorted(cluster.events, key=lambda e: e.code):
            if event.api_maturity == "provisional":
                continue
            fields = [resolver.resolve(cluster.id, item) for item in event.fields]
            # Some fields only specify fieldId, and some specify neither spelling.
            for index, event_field in enumerate(fields):
                if event_field.get("id") is None:
                    event_field["id"] = index
            cluster_events[event.name] = {
                "id": event.code,
                "priority": event.priority,
                "fields": fields,
                **(
                    {"conformance": event.conformance}
                    if event.conformance is not None
                    else {}
                ),
            }
        if cluster_events:
            events[camel_case(cluster.name)] = cluster_events
    return events


def apply_command_overrides(commands: dict, overrides: dict) -> None:
    for cluster_name, cluster_overrides in overrides.items():
        if cluster_name not in commands:
            raise ValueError(f"Unknown command override cluster: {cluster_name}")

        for command_name, command_overrides in cluster_overrides.items():
            if command_name not in commands[cluster_name]:
                raise ValueError(
                    f"Unknown command override: {cluster_name}.{command_name}"
                )

            command = commands[cluster_name][command_name]
            for key, value in command_overrides.items():
                if key != "args":
                    command[key] = value
                    continue

                args_by_name = {arg["name"]: arg for arg in command["args"]}
                for arg_override in value:
                    arg_name = arg_override["name"]
                    if arg_name not in args_by_name:
                        raise ValueError(
                            "Unknown command argument override: "
                            f"{cluster_name}.{command_name}.{arg_name}"
                        )
                    args_by_name[arg_name].update(arg_override)


def apply_attribute_overrides(clusters: dict, overrides: dict) -> None:
    clusters_by_name = {cluster["name"]: cluster for cluster in clusters.values()}
    for cluster_name, cluster_overrides in overrides.items():
        if cluster_name not in clusters_by_name:
            raise ValueError(f"Unknown attribute override cluster: {cluster_name}")

        attributes = clusters_by_name[cluster_name].get("attributes", {})
        attributes_by_name = {
            attribute.get("name", attribute.get("define")): attribute
            for attribute in attributes.values()
        }
        for attribute_name, attribute_override in cluster_overrides.items():
            if attribute_name not in attributes_by_name:
                raise ValueError(
                    f"Unknown attribute override: {cluster_name}.{attribute_name}"
                )
            attributes_by_name[attribute_name].update(attribute_override)


def apply_cluster_overrides(
    clusters: dict[str, dict], overrides: dict[str, dict]
) -> None:
    clusters_by_name = {cluster["name"]: cluster for cluster in clusters.values()}
    for cluster_name, override in overrides.items():
        if cluster_name not in clusters_by_name:
            raise ValueError(f"Unknown cluster override: {cluster_name}")
        cluster = clusters_by_name[cluster_name]
        for attribute_id, attribute_override in override.get("attributes", {}).items():
            if attribute_id not in cluster.get("attributes", {}):
                raise ValueError(
                    f"Unknown attribute override: {cluster_name}.{attribute_id}"
                )
            cluster["attributes"][attribute_id].update(attribute_override)
        features_by_code = {
            feature["code"]: feature
            for feature in cluster.get("features", {}).values()
            if "code" in feature
        }
        for feature_code, feature_override in override.get("features", {}).items():
            if feature_code not in features_by_code:
                raise ValueError(
                    f"Unknown feature override: {cluster_name}.{feature_code}"
                )
            features_by_code[feature_code].update(feature_override)
        cluster.update(
            {
                key: value
                for key, value in override.items()
                if key not in ("attributes", "features")
            }
        )


def find_connectedhomeip_source(data_model_path: Path) -> Path:
    for path in (data_model_path, *data_model_path.parents):
        if (path / "src" / "app" / "clusters").is_dir():
            return path
    raise ValueError(
        f"Could not find the connectedhomeip source root from {data_model_path}"
    )


def read_code_driven_clusters(connectedhomeip_source: Path) -> set[str]:
    config = (
        connectedhomeip_source
        / "src"
        / "app"
        / "common"
        / "templates"
        / "config-data.yaml"
    ).read_text()
    section = re.search(
        r"^CodeDrivenClusters:\s*\n(?P<body>(?:^[ \t].*\n?)*)",
        config,
        re.MULTILINE,
    )
    if section is None:
        raise ValueError("Could not find CodeDrivenClusters in config-data.yaml")
    return set(re.findall(r"^\s+-\s+(.+?)\s*$", section["body"], re.MULTILINE))


def add_code_driven_attributes(
    clusters: dict[str, dict], connectedhomeip_source: Path
) -> None:
    code_driven_clusters = read_code_driven_clusters(connectedhomeip_source)
    for cluster in clusters.values():
        if cluster["name"] not in code_driven_clusters:
            continue
        for attribute in cluster.get("attributes", {}).values():
            attribute["code_driven"] = True


def add_chip_attribute_setters(
    clusters: dict[str, dict], connectedhomeip_source: Path
) -> None:
    header_cache: dict[Path, str | None] = {}
    for cluster in clusters.values():
        include = cluster.get("chip_include")
        if "chip_include" not in cluster:
            cluster_path = camel_case_to_snake_case(
                camel_case(cluster["name"])
            ).replace("_", "-")
            cluster_class = f"{camel_case(cluster['name'])}Cluster"
            include = f"#include <app/clusters/{cluster_path}-server/{cluster_class}.h>"
        if include is None:
            continue
        match = re.fullmatch(r"#include <(.+)>", include)
        if match is None:
            raise ValueError(f"Invalid CHIP include: {include}")

        header = connectedhomeip_source / "src" / match[1]
        if header not in header_cache:
            header_cache[header] = header.read_text() if header.is_file() else None
        contents = header_cache[header]
        if contents is None:
            continue

        for attribute in cluster.get("attributes", {}).values():
            name = attribute.get("name", attribute.get("define"))
            if name is None:
                continue
            setter = f"Set{name}"
            if re.search(rf"\b{re.escape(setter)}\s*\(", contents):
                attribute["chip_setter"] = setter


def find_esp_matter_source(connectedhomeip_source: Path) -> Path:
    candidates = (
        connectedhomeip_source.parent / "esp-matter",
        Path(__file__).resolve().parents[2] / "esp-matter",
    )
    for path in candidates:
        if (path / "components" / "esp_matter" / "data_model").is_dir():
            return path
    raise ValueError("Could not find the esp-matter source root")


def add_espm_config_attributes(
    clusters: dict[str, dict], esp_matter_source: Path
) -> None:
    generated_clusters = (
        esp_matter_source
        / "components"
        / "esp_matter"
        / "data_model"
        / "generated"
        / "clusters"
    )
    for cluster in clusters.values():
        namespace = cluster.get("esp_matter_namespace", cluster_key(cluster["name"]))
        source = generated_clusters / namespace / f"{namespace}.cpp"
        if not source.is_file():
            continue
        contents = source.read_text()

        for attribute in cluster.get("attributes", {}).values():
            name = attribute.get("name", attribute.get("define"))
            if name is None:
                continue
            creator = f"create_{camel_case_to_snake_case(name)}"
            function = re.search(
                rf"attribute_t\s*\*{re.escape(creator)}\s*\([^)]*\)\s*\{{(.*?)\n\}}",
                contents,
                re.DOTALL,
            )
            if function is None:
                continue
            create_call = re.search(
                r"esp_matter::attribute::create\s*\([^;]+\);",
                function[1],
                re.DOTALL,
            )
            if create_call is None:
                continue
            internally_managed = "ATTRIBUTE_FLAG_MANAGED_INTERNALLY" in create_call[0]
            attribute["espm_volatile"] = (
                "ATTRIBUTE_FLAG_NONVOLATILE" not in create_call[0]
            )
            attribute["espm_internal"] = internally_managed
            if not internally_managed:
                config = re.search(
                    rf"\b{re.escape(creator)}\s*\(\s*cluster\s*,\s*config->(\w+)\s*\)",
                    contents,
                )
                if config is not None:
                    attribute["espm_config"] = config[1]
                else:
                    attribute["espm_create"] = creator


def post_process_clusters(
    raw_clusters: list[Cluster], commands: dict, events: dict
) -> dict[str, dict]:
    clusters = {}
    for cluster in sorted(raw_clusters, key=lambda c: c.id):
        cluster_data: dict[str, ...] = {
            "name": cluster.name,
            "revision": cluster.revision,
        }

        features = {}
        for feature in cluster.features:
            features[str(feature.bit)] = {
                "code": feature.code,
                "name": feature.name,
                **(
                    {"conformance": feature.conformance}
                    if feature.conformance is not None
                    else {}
                ),
            }
        if features:
            cluster_data["features"] = features

        attributes = {}
        for attr in cluster.attributes:
            attribute_data = filter_none(
                {
                    "define": attr.define,
                    "name": attr.name,
                    "type": attr.type,
                    "nullable": True if attr.is_nullable else None,
                    "server": True if attr.side in ("server", "either") else None,
                    "client": True if attr.side in ("client", "either") else None,
                    "min": attr.min,
                    "max": attr.max,
                    "writable": attr.writable,
                    "optional": attr.optional,
                    "default": attr.default,
                    "conformance": attr.conformance,
                }
            )
            attributes[str(attr.code)] = attribute_data

        if attributes:
            cluster_data["attributes"] = attributes
        cluster_name = camel_case(cluster.name)
        if cluster_name in commands:
            cluster_data["commands"] = commands[cluster_name]
        if cluster_name in events:
            cluster_data["events"] = events[cluster_name]

        clusters[str(cluster.id)] = cluster_data
    return clusters


def post_process_device_types(
    raw_device_types: list[DeviceType], raw_clusters: list[Cluster]
) -> dict[str, dict]:
    device_types = {}

    raw_clusters_by_name = {c.name: c for c in raw_clusters}

    for raw_device_type in sorted(raw_device_types, key=lambda item: item.device_id):
        device_type: dict[str, ...] = {
            "name": raw_device_type.name,
            "revision": raw_device_type.revision,
        }
        clusters = {}
        cluster_configs = sorted(
            raw_device_type.clusters,
            key=lambda item: (
                raw_clusters_by_name[item.name].id
                if item.name in raw_clusters_by_name
                else 0xFFFFFFFF
            ),
        )
        for cluster_config in cluster_configs:
            cluster = raw_clusters_by_name.get(cluster_config.name)
            if not cluster:
                if cluster_key(cluster_config.name) in EXCLUDED_CLUSTERS:
                    continue
                print(f"WARNING: {cluster_config.name} cluster not found!")
                continue

            clusters[str(cluster.id)] = filter_empty(
                {
                    "name": cluster_config.name,
                    "server": cluster_config.server,
                    "client": cluster_config.client,
                    "server_locked": cluster_config.server_locked,
                    "client_locked": cluster_config.client_locked,
                    "features": cluster_config.features,
                    "required_attributes": cluster_config.required_attributes,
                    "required_commands": cluster_config.required_commands,
                }
            )

        device_type["clusters"] = clusters
        device_types[str(raw_device_type.device_id)] = device_type

    return device_types


def fixup(device_types):
    # TODO: doorbell revision is missing
    ...


def sanitize_description(description: str) -> str:
    lines = []
    for line in description.split("\n"):
        line = line.strip()
        # remove duplicate spaces
        line = re.sub(r" +", " ", line)
        lines.append(line)
    return "\n".join(lines)


def command_arg_to_doc(
    arg: CommandArg, command_args: list[dict], indent: int = 4
) -> str:
    arg_dict = None
    for command_arg in command_args:
        if command_arg["name"] == arg.name:
            arg_dict = command_arg

    optional = arg.optional
    comment_str = ""
    extra_lines = []

    if "bitmap_masks" in arg_dict:
        optional = True
        comment_str = "bitmap: " + ", ".join(arg_dict["bitmap_masks"])

    if "enum_values" in arg_dict:
        comment_str = "enum: " + ", ".join(arg_dict["enum_values"])

    if "default" in arg_dict:
        optional = True
        comment_str = f"default: {arg_dict['default']} "
    optional_str = "# " if optional else ""
    comment_str = f"# {comment_str}" if comment_str else ""
    return "\n".join(
        [
            f"{' ' * indent}{optional_str}"
            f"{camel_case_to_snake_case(arg.name)}: {comment_str}".rstrip()
        ]
        + extra_lines
    )


def generate_command_documentation(
    clusters: list[Cluster], processed_commands: dict
) -> str:
    lines = [
        "This file is automatically generated by tools/zap_converter.py. Don't edit it.\n\n"
        "Replace `some_endpoint` with a Matter endpoint id or the id assigned to an endpoint. "
        "The equivalent explicit `endpoint`, `cluster`, and `command` form is also supported.\n"
    ]
    for cluster in sorted(clusters, key=lambda c: c.id):
        cluster_name = camel_case(cluster.name)
        if cluster_key(cluster.name) in EXCLUDED_CLUSTERS:
            lines.append(
                f"# {cluster_name}\n\n> This cluster is not supported by esp-matter.\n"
            )
            continue
        client_commands = [c for c in cluster.commands if c.source == "client"]
        if not client_commands:
            continue
        lines.append(
            f"# {cluster_name}\n\n{sanitize_description(cluster.description)}\n\n```yaml"
        )
        yaml_lines = []
        for command in sorted(client_commands, key=lambda c: c.code):
            command_dict = processed_commands[cluster_name][command.name]
            command_lines = []
            if command.description:
                command_lines.append(
                    "# "
                    + sanitize_description(command.description).replace("\n", "\n# ")
                )
            if command.args:
                command_lines.append("matter.send_command:")
                command_lines.append(
                    "  path: some_endpoint."
                    f"{camel_case_to_snake_case(cluster_name)}."
                    f"{camel_case_to_snake_case(command.name)}"
                )
                command_lines.append("  arguments:")
                for arg in command.args:
                    command_lines.append(command_arg_to_doc(arg, command_dict["args"]))
            else:
                command_lines.append(
                    "matter.send_command: some_endpoint."
                    f"{camel_case_to_snake_case(cluster_name)}."
                    f"{camel_case_to_snake_case(command.name)}"
                )
            yaml_lines.append("\n".join(command_lines))
        lines.append("\n\n".join(yaml_lines))
        lines.append("```\n")
    return "\n".join(lines)


def generate_attribute_documentation(clusters: list[Cluster]) -> str:
    lines = [
        "This file is automatically generated by tools/zap_converter.py. Don't edit it.\n\n"
        "Replace `some_endpoint` with a Matter endpoint id or the id assigned to an endpoint. "
        "The equivalent explicit `endpoint`, `cluster`, and `attribute` form is also supported.\n"
    ]
    for cluster in sorted(clusters, key=lambda c: c.id):
        cluster_name = camel_case(cluster.name)
        if cluster_key(cluster.name) in EXCLUDED_CLUSTERS:
            lines.append(
                f"# {cluster_name}\n\n> This cluster is not supported by esp-matter.\n"
            )
            continue
        attributes = [
            attribute
            for attribute in cluster.attributes
            if attribute.name is not None and attribute.side in ("server", "either")
        ]
        if not attributes:
            continue
        lines.append(
            f"# {cluster_name}\n\n{sanitize_description(cluster.description)}\n\n```yaml"
        )
        yaml_lines = []
        for attribute in sorted(attributes, key=lambda a: a.code):
            yaml_lines.append(
                "\n".join(
                    [
                        "matter.set_attribute:",
                        "  path: some_endpoint."
                        f"{camel_case_to_snake_case(cluster_name)}."
                        f"{camel_case_to_snake_case(attribute.name)}",
                        f"  value:  # {attribute.type}",
                    ]
                )
            )
        lines.append("\n\n".join(yaml_lines))
        lines.append("```\n")
    return "\n".join(lines)


def generate_device_type_documentation(
    device_types: dict[str, dict],
    raw_device_types: list[DeviceType],
    clusters: list[Cluster],
) -> str:
    lines = [
        "This file is automatically generated by tools/zap_converter.py. Don't edit it.\n\n"
        "The following examples list every Matter device type. Optional features "
        "can be enabled with `with_features`. Features already required by a device type and "
        "features disallowed by it are omitted. Features inherited from required clusters "
        "are shown commented out unless they belong to an unresolved feature choice.\n"
    ]
    clusters_by_id = {cluster.id: cluster for cluster in clusters}
    for raw_device_type in sorted(raw_device_types, key=lambda item: item.device_id):
        name = raw_device_type.name
        if name in EXCLUDED_DEVICE_TYPES:
            lines.append(
                f"# {name}\n\n> This device type is not supported by esp-matter.\n"
            )
            continue
        device_type = device_types[str(raw_device_type.device_id)]
        features: dict[str, str | None] = {}
        inherited_features: dict[str, str | None] = {}
        feature_choices: list[tuple[Choice, dict[str, str | None]]] = []
        feature_choice_keys: set[tuple[int, int | None, tuple[str, ...]]] = set()
        for cluster_id, cluster_config in device_type["clusters"].items():
            if not cluster_config.get("server") and cluster_config.get("server_locked"):
                continue
            cluster = clusters_by_id[int(cluster_id)]
            conformance = cluster_config.get("features", {})

            def conformance_type(feature_code: str) -> str | None:
                feature = conformance.get(feature_code, {})
                rule = feature.get("conformance")
                if not isinstance(rule, dict) or not rule:
                    return None
                return next(iter(rule))

            def feature_source(feature: Feature) -> str | None:
                feature_name = camel_case_to_snake_case(camel_case(feature.name))
                feature_rule_type = conformance_type(feature.code)
                if feature_rule_type in (
                    "mandatory",
                    "disallowed",
                ):
                    return None
                # Device types refine the cluster's feature conformance. An
                # omitted feature keeps the availability defined by the cluster.
                # Features on optional clusters were already documented before
                # required clusters began inheriting their cluster features.
                required = cluster_config.get("server", False) and cluster_config.get(
                    "server_locked", False
                )
                if feature_rule_type == "optional" or not required:
                    return "explicit"
                return "inherited"

            def add_feature(feature: Feature) -> None:
                source = feature_source(feature)
                if source is None:
                    return
                feature_name = camel_case_to_snake_case(camel_case(feature.name))
                if source == "explicit":
                    inherited_features.pop(feature_name, None)
                    features.setdefault(feature_name, feature.summary)
                elif feature_name not in features:
                    inherited_features.setdefault(feature_name, feature.summary)

            choices: dict[Choice, list[Feature]] = defaultdict(list)
            for feature in cluster.features:
                feature_conformance = Conformance.from_dict(feature.conformance)
                choice = (
                    feature_conformance.choice
                    if feature_conformance is not None
                    else None
                )
                if choice is None:
                    add_feature(feature)
                    continue
                choices[choice].append(feature)

            for choice, choice_members in choices.items():
                mandatory_count = sum(
                    conformance_type(feature.code) == "mandatory"
                    for feature in choice_members
                )
                if choice.max is not None and mandatory_count >= choice.max:
                    continue
                choice_features = {}
                for feature in choice_members:
                    if feature_source(feature) is None:
                        continue
                    feature_name = camel_case_to_snake_case(camel_case(feature.name))
                    choice_features[feature_name] = feature.summary
                    add_feature(feature)
                if choice_features and mandatory_count < choice.min:
                    # An unresolved choice requires user input, even when its
                    # features are inherited from a required cluster.
                    for feature_name, summary in choice_features.items():
                        inherited_features.pop(feature_name, None)
                        features.setdefault(feature_name, summary)
                    choice_key = (choice.min, choice.max, tuple(choice_features))
                    if choice_key not in feature_choice_keys:
                        feature_choice_keys.add(choice_key)
                        feature_choices.append((choice, choice_features))

        lines.append(f"# {name}\n\n```yaml\nmatter:\n  endpoints:\n    1:")
        if features or inherited_features:
            lines.append(f"      {name}:\n        with_features:")
            choice_feature_names = {
                feature_name
                for _, choice_features in feature_choices
                for feature_name in choice_features
            }
            for feature_name, summary in features.items():
                if feature_name in choice_feature_names:
                    continue
                comment = f" # {sanitize_description(summary)}" if summary else ""
                lines.append(f"          - {feature_name}{comment}")
            for choice, choice_features in feature_choices:
                feature_names = ", ".join(choice_features)
                explicit_choice_features = {
                    feature_name: summary
                    for feature_name, summary in choice_features.items()
                    if feature_name in features
                }
                if not explicit_choice_features:
                    continue
                if choice.min == 1 and choice.max == 1:
                    requirement = f"Exactly one of {feature_names} must be enabled."
                else:
                    requirement = f"At least one of {feature_names} must be enabled."
                lines.append(f"          # {requirement}")
                for feature_name, summary in explicit_choice_features.items():
                    comment = f" # {sanitize_description(summary)}" if summary else ""
                    lines.append(f"          - {feature_name}{comment}")
            for feature_name, summary in inherited_features.items():
                if feature_name in choice_feature_names:
                    continue
                comment = f" # {sanitize_description(summary)}" if summary else ""
                lines.append(f"          # - {feature_name}{comment}")
            for choice, choice_features in feature_choices:
                inherited_choice_features = {
                    feature_name: summary
                    for feature_name, summary in choice_features.items()
                    if feature_name in inherited_features
                }
                if not inherited_choice_features:
                    continue
                feature_names = ", ".join(choice_features)
                if choice.min == 1 and choice.max == 1:
                    requirement = f"Exactly one of {feature_names} must be enabled."
                else:
                    requirement = f"At least one of {feature_names} must be enabled."
                if not any(
                    feature_name in features for feature_name in choice_features
                ):
                    lines.append(f"          # {requirement}")
                for feature_name, summary in inherited_choice_features.items():
                    comment = f" # {sanitize_description(summary)}" if summary else ""
                    lines.append(f"          # - {feature_name}{comment}")
        else:
            lines.append(f"      {name}:")

        optional_server_clusters = [
            (cluster_id, cluster_config)
            for cluster_id, cluster_config in device_type["clusters"].items()
            if not cluster_config.get("server_locked", False)
        ]
        optional_client_clusters = [
            (cluster_id, cluster_config)
            for cluster_id, cluster_config in device_type["clusters"].items()
            if not cluster_config.get("client_locked", False)
        ]
        if optional_server_clusters:
            lines.append("      clusters:")
            lines.append(
                f"        # The following server clusters are optional to {name};"
            )
            for cluster_id, cluster_config in optional_server_clusters:
                cluster = clusters_by_id[int(cluster_id)]
                cluster_name = camel_case_to_snake_case(camel_case(cluster.name))
                description = sanitize_description(cluster.description).replace(
                    "\n", " "
                )
                lines.append(f"        {cluster_name}: # {description}")
            if optional_client_clusters:
                lines.append(
                    "        # Client clusters aren't supported by esphome-matter yet."
                )
                for cluster_id, cluster_config in optional_client_clusters:
                    cluster = clusters_by_id[int(cluster_id)]
                    cluster_name = camel_case_to_snake_case(camel_case(cluster.name))
                    description = sanitize_description(cluster.description).replace(
                        "\n", " "
                    )
                    lines.append(f"        # {cluster_name}: # {description}")
        elif optional_client_clusters:
            lines.append("      clusters:")
            lines.append(
                f"        # The following client clusters are optional to {name}, but "
                "client clusters aren't supported by esphome-matter yet;"
            )
            for cluster_id, cluster_config in optional_client_clusters:
                cluster = clusters_by_id[int(cluster_id)]
                cluster_name = camel_case_to_snake_case(camel_case(cluster.name))
                description = sanitize_description(cluster.description).replace(
                    "\n", " "
                )
                lines.append(f"        # {cluster_name}: # {description}")
        lines.append("```\n")
    return "\n".join(lines)


def generate_event_documentation(
    clusters: list[Cluster], processed_events: dict
) -> str:
    lines = [
        "This file is automatically generated by tools/zap_converter.py. Don't edit it.\n\n"
        "Replace `some_endpoint` with a Matter endpoint id or the id assigned to an endpoint. "
        "The equivalent explicit `endpoint`, `cluster`, and `event` form is also supported.\n"
    ]
    for cluster in sorted(clusters, key=lambda c: c.id):
        cluster_name = camel_case(cluster.name)
        if cluster_key(cluster.name) in EXCLUDED_CLUSTERS:
            lines.append(
                f"# {cluster_name}\n\n> This cluster is not supported by esp-matter.\n"
            )
            continue
        events = [e for e in cluster.events if e.api_maturity != "provisional"]
        if not events:
            continue
        lines.append(
            f"# {cluster_name}\n\n{sanitize_description(cluster.description)}\n\n```yaml"
        )
        yaml_lines = []
        for event in sorted(events, key=lambda e: e.code):
            event_dict = processed_events[cluster_name][event.name]
            event_lines = []
            if event.description:
                event_lines.append(
                    "# " + sanitize_description(event.description).replace("\n", "\n# ")
                )
            event_lines.append(
                "matter.send_event:\n  path: some_endpoint."
                f"{camel_case_to_snake_case(cluster_name)}."
                f"{camel_case_to_snake_case(event.name)}"
            )
            if event.fields:
                event_lines.append("  fields:")
                for event_field in event.fields:
                    event_lines.append(
                        command_arg_to_doc(event_field, event_dict["fields"], indent=4)
                    )
            yaml_lines.append("\n".join(event_lines))
        lines.append("\n\n".join(yaml_lines))
        lines.append("```\n")
    return "\n".join(lines)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Convert the Matter ZAP data model for use by esphome-matter."
    )
    parser.add_argument(
        "data_model_path",
        nargs="?",
        type=Path,
        default=Path("../../connectedhomeip/src/app/zap-templates/zcl/data-model/chip"),
        help=f"path to the ZAP data model",
    )
    parser.add_argument(
        "output_path",
        nargs="?",
        type=Path,
        default=Path("../components/matter/data_model"),
        help=f"output path",
    )
    parser.add_argument(
        "--esp-matter-path",
        type=Path,
        help="path to the esp-matter source root",
    )
    return parser.parse_args()


def main():
    args = parse_args()
    raw_device_types, raw_clusters, enums, bitmaps, structs = parse_data_model(
        args.data_model_path
    )
    documentation_device_types = raw_device_types
    documentation_clusters = raw_clusters
    raw_device_types = [
        device_type
        for device_type in raw_device_types
        if device_type.name not in EXCLUDED_DEVICE_TYPES
    ]
    raw_clusters = [
        cluster
        for cluster in raw_clusters
        if cluster_key(cluster.name) not in EXCLUDED_CLUSTERS
    ]

    field_resolver = FieldResolver(enums, bitmaps, structs)
    commands = post_process_commands(raw_clusters, field_resolver)
    events = post_process_events(raw_clusters, field_resolver)
    device_types = post_process_device_types(raw_device_types, raw_clusters)
    fixup(device_types)

    with open(args.output_path / "overrides" / "commands.json") as file:
        command_overrides = json.load(file)
    apply_command_overrides(commands, command_overrides)
    clusters = post_process_clusters(raw_clusters, commands, events)

    with open(args.output_path / "overrides" / "clusters.json") as file:
        cluster_overrides = json.load(file)
    apply_cluster_overrides(clusters, cluster_overrides)
    with open(args.output_path / "overrides" / "attributes.json") as file:
        attribute_overrides = json.load(file)
    apply_attribute_overrides(clusters, attribute_overrides)
    connectedhomeip_source = find_connectedhomeip_source(args.data_model_path.resolve())
    add_code_driven_attributes(clusters, connectedhomeip_source)
    add_chip_attribute_setters(clusters, connectedhomeip_source)
    esp_matter_source = (
        args.esp_matter_path.resolve()
        if args.esp_matter_path is not None
        else find_esp_matter_source(connectedhomeip_source)
    )
    add_espm_config_attributes(clusters, esp_matter_source)

    with open(args.output_path / "device_types.json", "w") as file:
        json.dump(device_types, file, indent=2)

    with open(args.output_path / "clusters.json", "w") as file:
        json.dump(clusters, file, indent=2)

    documentation_path = Path(__file__).resolve().parent.parent / "docs" / "generated"
    documentation_path.mkdir(parents=True, exist_ok=True)
    with open(documentation_path / "commands.md", "w") as file:
        file.write(generate_command_documentation(documentation_clusters, commands))
    # with open(documentation_path / "attributes.md", "w") as file:
    #     file.write(generate_attribute_documentation(documentation_clusters))
    with open(documentation_path / "device_types.md", "w") as file:
        file.write(
            generate_device_type_documentation(
                device_types, documentation_device_types, documentation_clusters
            )
        )
    with open(documentation_path / "events.md", "w") as file:
        file.write(generate_event_documentation(documentation_clusters, events))

    arg_types = defaultdict(int)
    for cl in commands.values():
        for c in cl.values():
            for arg in c["args"]:
                arg_types[arg["type"]] += 1
    print("command arg types: ", format_counter(arg_types))


if __name__ == "__main__":
    main()
