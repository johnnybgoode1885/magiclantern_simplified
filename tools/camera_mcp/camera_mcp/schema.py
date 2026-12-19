"""Host-side checks against generated tool input schemas."""
from __future__ import annotations

import re
from typing import Any


def check_arguments(schema: dict, arguments: Any) -> str | None:
    return _check(schema, arguments, "$")


def _check(schema: dict, value: Any, path: str) -> str | None:
    if not schema:
        return None
    expected = schema.get("type")
    if expected == "object":
        if not isinstance(value, dict):
            return f"{path} must be an object"
        props = schema.get("properties") or {}
        if schema.get("additionalProperties") is False:
            for key in value:
                if key not in props:
                    return "unknown input field"
        for key in schema.get("required") or []:
            if key not in value:
                return "missing required field"
        for key, child in value.items():
            if key in props:
                err = _check(props[key], child, f"{path}.{key}")
                if err:
                    return err
        return None
    if expected == "array":
        if not isinstance(value, list):
            return f"{path} must be an array"
        if "minItems" in schema and len(value) < int(schema["minItems"]):
            return f"{path} has too few items"
        if "maxItems" in schema and len(value) > int(schema["maxItems"]):
            return f"{path} has too many items"
        item_schema = schema.get("items") or {}
        for i, item in enumerate(value):
            err = _check(item_schema, item, f"{path}[{i}]")
            if err:
                return err
        return None
    if expected == "string":
        if not isinstance(value, str):
            return "field must be string"
        if "maxLength" in schema and len(value) > int(schema["maxLength"]):
            return "string exceeds maxLength"
        if "enum" in schema and value not in schema["enum"]:
            return "field is not an allowed enum value"
        pattern = schema.get("pattern")
        if pattern and re.fullmatch(pattern, value) is None:
            return "string does not match pattern"
        return None
    if expected == "integer":
        if isinstance(value, bool) or not isinstance(value, int):
            return "field must be integer"
        if "minimum" in schema and value < int(schema["minimum"]):
            return "integer below minimum"
        if "maximum" in schema and value > int(schema["maximum"]):
            return "integer above maximum"
        return None
    if expected == "boolean":
        if not isinstance(value, bool):
            return "field must be boolean"
        return None
    return None
