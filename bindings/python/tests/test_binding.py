from unittest import TestCase

from tree_sitter import Language, Parser
import tree_sitter_markdown


class TestLanguage(TestCase):
    def test_atx_heading_content(self):
        parser = Parser(Language(tree_sitter_markdown.language()))
        for source, expected in [
            (b"## go ##\n", b"go"),
            (b"## go ##", b"go"),
            (b"## go ", b"go"),
            (b"## go\t### \t\r\n", b"go"),
            (b"## go#\n", b"go#"),
            (b"### foo ### b\n", b"foo ### b"),
            (b"# foo \\#\n", b"foo \\#"),
            (b"# foo # bar ##\n", b"foo # bar"),
            (b"##\n", None),
            (b"# #\n", None),
        ]:
            with self.subTest(source=source):
                heading = parser.parse(source).root_node.children[0].children[0]
                self.assertEqual(heading.type, "atx_heading")
                content = heading.child_by_field_name("heading_content")
                self.assertEqual(content.text if content else None, expected)

    def test_can_load_block_grammar(self):
        try:
            Parser(Language(tree_sitter_markdown.language()))
        except Exception:
            self.fail("Error loading Markdown block grammar")

    def test_can_load_inline_grammar(self):
        try:
            Parser(Language(tree_sitter_markdown.inline_language()))
        except Exception:
            self.fail("Error loading Markdown inline grammar")
