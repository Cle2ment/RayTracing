import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, patch

import translate_readme

PARAGRAPH = "Run `demo` and see the [guide](https://example.com/docs)."
TRANSLATED = "Lancez `demo` et consultez le [guide](https://example.com/docs)."


def reply(content, finish_reason="stop"):
    message = SimpleNamespace(content=content)
    choice = SimpleNamespace(finish_reason=finish_reason, message=message)
    return SimpleNamespace(choices=[choice])


class TranslateReadmeTests(unittest.TestCase):
    def setUp(self):
        self.client = Mock()
        self.create = self.client.chat.completions.create

    def test_reassembles_translation_without_sending_fenced_code(self):
        fence = "\n\n```sh\ndemo --help\n```\n\n"
        translations = {"# Demo": "# Démo", PARAGRAPH: TRANSLATED}
        sent = []

        def respond(**kwargs):
            lines = json.loads(kwargs["messages"][-1]["content"])
            sent.extend(lines.values())
            translated = {key: translations[line] for key, line in lines.items()}
            return reply(json.dumps(translated))

        self.create.side_effect = respond
        source = f"# Demo{fence}{PARAGRAPH}\n"
        result = translate_readme.translate_markdown(
            self.client, source, "fr", "French"
        )
        self.assertEqual(result, f"# Démo{fence}{TRANSLATED}\n")
        self.assertCountEqual(sent, translations)

    def test_rejects_incomplete_invalid_or_tampered_responses(self):
        source = f"# Demo\n{PARAGRAPH}\n"
        valid = {"1": "# Démo", "2": TRANSLATED}
        changed_code = TRANSLATED.replace("`demo`", "`other`")
        changed_link = TRANSLATED.replace("/docs", "/elsewhere")
        for case, reason, payload in [
            ("truncated", "length", valid),
            ("missing line", "stop", {"2": TRANSLATED}),
            ("extra line", "stop", valid | {"3": "Inattendu"}),
            ("null line", "stop", valid | {"2": None}),
            ("empty line", "stop", valid | {"2": ""}),
            ("embedded newline", "stop", valid | {"2": TRANSLATED + "\nSuite."}),
            ("invalid JSON", "stop", "{"),
            ("changed code", "stop", valid | {"2": changed_code}),
            ("changed link", "stop", valid | {"2": changed_link}),
        ]:
            content = json.dumps(payload) if isinstance(payload, dict) else payload
            self.create.return_value = reply(content, reason)
            with self.subTest(case=case), self.assertRaises(ValueError):
                translate_readme.translate_markdown(self.client, source, "fr", "French")

    def test_main_preserves_existing_output_on_failure(self):
        self.create.return_value = reply("{")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "README.md").write_text("# Demo\n", encoding="utf-8")
            output, original = root / "translated.md", b"# Existing translation\n"
            output.write_bytes(original)
            argv = ["test", "--lang=fr", "--lang-name=French", "--output=translated.md"]
            script = root / ".github/scripts/translate_readme.py"
            openai = SimpleNamespace(OpenAI=Mock(return_value=self.client))
            with (
                patch.object(translate_readme, "__file__", str(script)),
                patch.multiple(sys, argv=argv, stderr=Mock()),
                patch.dict(sys.modules, {"openai": openai}),
                patch.dict(os.environ, {"DEEPSEEK_API_KEY": "fake"}, clear=True),
                self.assertRaises(SystemExit) as raised,
            ):
                translate_readme.main()
            self.create.assert_called()
            self.assertTrue(raised.exception.code)
            self.assertEqual(output.read_bytes(), original)


if __name__ == "__main__":
    unittest.main()
