from unittest import TestCase

from tree_sitter import Language, Parser
import tree_sitter_markdown


class TestLanguage(TestCase):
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

    def test_queries_are_available(self):
        self.assertIsNotNone(tree_sitter_markdown.HIGHLIGHTS_QUERY)
        self.assertIsNotNone(tree_sitter_markdown.INLINE_HIGHLIGHTS_QUERY)
