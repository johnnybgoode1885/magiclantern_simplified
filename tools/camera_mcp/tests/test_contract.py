#!/usr/bin/env python3
import json
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class ContractTests(unittest.TestCase):
    def test_every_schema_is_closed_and_required_keys_exist(self):
        doc = json.loads((ROOT / "protocol" / "tools.schema.json").read_text(encoding="utf-8"))
        registry = json.loads((ROOT / "protocol" / "registry.json").read_text(encoding="utf-8"))
        names = [t["name"] for t in doc["tools"]]
        self.assertEqual(len(names), len(set(names)))
        self.assertEqual(names, [t["name"] for t in registry["tools"]])
        self.assertGreaterEqual(len(names), 100)
        for tool in doc["tools"]:
            schema = tool["inputSchema"]
            self.assertEqual(schema.get("type"), "object", tool["name"])
            self.assertIs(schema.get("additionalProperties"), False, tool["name"])
            props = schema.get("properties") or {}
            for key in schema.get("required") or []:
                self.assertIn(key, props, tool["name"])
            self.assertIn("readOnlyHint", tool["annotations"])
            self.assertIn("destructiveHint", tool["annotations"])
            self.assertIn("idempotentHint", tool["annotations"])
            self.assertIn("openWorldHint", tool["annotations"])

    def test_error_catalog_matches_design(self):
        errors = json.loads((ROOT / "protocol" / "errors.json").read_text(encoding="utf-8"))
        self.assertIn("UNSUPPORTED", errors["application"])
        self.assertIn("PHYSICAL_ACTION_REQUIRED", errors["application"])
        self.assertIn(-32602, errors["jsonrpc"])


if __name__ == "__main__":
    unittest.main()
