# SPDX-License-Identifier: Apache-2.0
"""A small JSON Schema checker for the keywords the MCP server's own schemas use (no third-party packages).

It checks: type (one or a list), enum, const, properties, required, additionalProperties (true, false or a schema),
items, minItems, maxItems, uniqueItems, minLength, maxLength, pattern, minimum, maximum, exclusiveMinimum,
exclusiveMaximum, anyOf and oneOf. Other keywords (default, title, ...) are ignored; a string's description is
quoted when it doesn't match its pattern. It is enough for the tools' inputSchema and outputSchema, which are written
to this subset; it isn't a general validator.
"""

from __future__ import annotations

import json
import re
from typing import Any, Dict, List

_TYPES = {
    "object": lambda v: isinstance(v, dict),
    "array": lambda v: isinstance(v, list),
    "string": lambda v: isinstance(v, str),
    "boolean": lambda v: isinstance(v, bool),
    "null": lambda v: v is None,
    "integer": lambda v: isinstance(v, int) and not isinstance(v, bool),
    "number": lambda v: isinstance(v, (int, float)) and not isinstance(v, bool),
}


def _where(path: str) -> str:
    return path or "the value"


def _check_type(value: Any, schema: Dict[str, Any], path: str) -> List[str]:
    want = schema.get("type")
    if want is None:
        return []
    names = want if isinstance(want, list) else [want]
    if any(_TYPES[n](value) for n in names):
        return []
    return [f"{_where(path)} must be {' or '.join(names)}"]


def _check_object(value: Dict[str, Any], schema: Dict[str, Any], path: str) -> List[str]:
    errors: List[str] = []
    props = schema.get("properties", {})
    for name in schema.get("required", []):
        if name not in value:
            errors.append(f"{_where(path)} needs {name!r}")
    extra = schema.get("additionalProperties", True)
    for name, item in value.items():
        sub = f"{path}.{name}" if path else name
        if name in props:
            errors += check(item, props[name], sub)
        elif extra is False:
            known = ", ".join(sorted(props)) or "none"
            errors.append(f"{_where(path)} has no {name!r} (it takes: {known})")
        elif isinstance(extra, dict):
            errors += check(item, extra, sub)
    return errors


def _check_array(value: List[Any], schema: Dict[str, Any], path: str) -> List[str]:
    errors: List[str] = []
    if "minItems" in schema and len(value) < schema["minItems"]:
        errors.append(f"{_where(path)} needs at least {schema['minItems']} items")
    if "maxItems" in schema and len(value) > schema["maxItems"]:
        errors.append(f"{_where(path)} takes at most {schema['maxItems']} items")
    if schema.get("uniqueItems") and len({repr(v) for v in value}) < len(value):
        errors.append(f"{_where(path)} has an item twice")
    items = schema.get("items")
    if isinstance(items, dict):
        for i, item in enumerate(value):
            errors += check(item, items, f"{path}[{i}]")
    return errors


def python_pattern(pattern: str) -> str:
    """A JSON Schema (ECMA-262) pattern in Python's terms: its "$" ends the text, where Python's also matches before a
    final newline."""
    out, i, in_class = [], 0, False
    while i < len(pattern):
        c = pattern[i]
        if c == "\\":
            out.append(pattern[i : i + 2])
            i += 2
            continue
        if c == "[":
            in_class = True
        elif c == "]":
            in_class = False
        out.append("\\Z" if c == "$" and not in_class else c)
        i += 1
    return "".join(out)


def _check_string(value: str, schema: Dict[str, Any], path: str) -> List[str]:
    errors: List[str] = []
    if "minLength" in schema and len(value) < schema["minLength"]:
        errors.append(f"{_where(path)} needs at least {schema['minLength']} characters")
    if "maxLength" in schema and len(value) > schema["maxLength"]:
        errors.append(f"{_where(path)} takes at most {schema['maxLength']} characters")
    if "pattern" in schema and not re.search(python_pattern(schema["pattern"]), value):
        if schema.get("description"):
            shown = json.dumps(value, ensure_ascii=False)
            errors.append(f"{_where(path)}: {shown} doesn't fit ({schema['description']})")
        else:
            errors.append(f"{_where(path)} must match {schema['pattern']}")
    return errors


def _check_number(value: float, schema: Dict[str, Any], path: str) -> List[str]:
    errors: List[str] = []
    if "minimum" in schema and value < schema["minimum"]:
        errors.append(f"{_where(path)} must be at least {schema['minimum']}")
    if "maximum" in schema and value > schema["maximum"]:
        errors.append(f"{_where(path)} must be at most {schema['maximum']}")
    if "exclusiveMinimum" in schema and value <= schema["exclusiveMinimum"]:
        errors.append(f"{_where(path)} must be more than {schema['exclusiveMinimum']}")
    if "exclusiveMaximum" in schema and value >= schema["exclusiveMaximum"]:
        errors.append(f"{_where(path)} must be less than {schema['exclusiveMaximum']}")
    return errors


def check(value: Any, schema: Dict[str, Any], path: str = "") -> List[str]:
    """What is wrong with value under schema (an empty list: nothing). path names the value in the messages."""
    errors = _check_type(value, schema, path)
    if errors:
        return errors
    if "enum" in schema and value not in schema["enum"]:
        return [f"{_where(path)} must be one of: {', '.join(map(str, schema['enum']))}"]
    if "const" in schema and value != schema["const"]:
        return [f"{_where(path)} must be {schema['const']!r}"]
    if isinstance(value, dict):
        errors += _check_object(value, schema, path)
    elif isinstance(value, list):
        errors += _check_array(value, schema, path)
    elif isinstance(value, str):
        errors += _check_string(value, schema, path)
    elif _TYPES["number"](value):
        errors += _check_number(value, schema, path)
    if "anyOf" in schema:
        tried = [check(value, s, path) for s in schema["anyOf"]]
        if all(tried):
            errors.append(f"{_where(path)} matches none of its forms: " + " | ".join("; ".join(t) for t in tried))
    if "oneOf" in schema:
        held = sum(1 for s in schema["oneOf"] if not check(value, s, path))
        if held != 1:
            errors.append(f"{_where(path)} must match exactly one of its forms ({held} match)")
    return errors
