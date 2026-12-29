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

    def test_pipe_table_cell_trailing_whitespace(self):
        parser = Parser(Language(tree_sitter_markdown.language()))
        for source, expected_header, expected_delimiter in (
            (b"| a | b  |\n| :---: | ---  |\n", [b"a ", b"b  "], [b":---: ", b"---  "]),
            (b"a | b  \n:---: | ---  \n", [b"a ", b"b"], [b":---: ", b"---"]),
            (b"|a|b|\n|---|---|\n", [b"a", b"b"], [b"---", b"---"]),
        ):
            with self.subTest(source=source):
                root = parser.parse(source).root_node
                table = root.named_children[0].named_children[0]
                self.assertEqual(table.type, "pipe_table")
                header, delimiter_row = table.named_children
                self.assertEqual(
                    [(cell.type, cell.text) for cell in header.named_children],
                    [("pipe_table_cell", text) for text in expected_header],
                )
                self.assertEqual(delimiter_row.type, "pipe_table_delimiter_row")
                self.assertEqual(
                    [(cell.type, cell.text) for cell in delimiter_row.named_children],
                    [("pipe_table_delimiter_cell", text) for text in expected_delimiter],
                )
