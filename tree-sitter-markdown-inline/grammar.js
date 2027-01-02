// This grammar only concerns the inline structure according to the CommonMark Spec
// (https://spec.commonmark.org/0.31.2/#inlines)
// For more information see README.md

/// <reference types="tree-sitter-cli/dsl" />

import * as common from '../common/common.js';

// Markdown inlines are not context free: whether a `*` or `[` is a delimiter depends on everything
// around it. So the external scanner finds all nodes before the first one is parsed, in the same way
// as described in https://spec.commonmark.org/0.31.2/#phase-2-inline-structure. The grammar only
// describes the resulting trees, and has no conflicts.
export default grammar({
    name: 'markdown_inline',

    externals: $ => [
        $._text,
        // Zero width, at the start of the text. This is where the external scanner reads ahead. If it
        // finds more tokens than it can remember, there is another one further on.
        $._plan,

        $._emphasis_open,
        $._emphasis_close,
        $._strong_emphasis_open,
        $._strong_emphasis_close,
        $._strikethrough_open,
        $._strikethrough_close,
        // For two tildes. This also contains the strikethrough between the inner tildes.
        $._double_strikethrough_open,
        $._double_strikethrough_close,
        $._second_delimiter,

        $._code_span_open,
        $._code_span_close,
        $._latex_open,
        $._latex_close,

        $.backslash_escape,
        // Zero width, before something that looks like an entity reference
        $._maybe_entity_reference,
        $.numeric_character_reference,
        $.uri_autolink,
        $.email_autolink,
        $.html_tag,
        common.EXTENSION_TAGS ? $.tag : $._tag,

        // The opening `[` or `!` for each kind of link and image
        $._inline_link_open,
        $._full_reference_link_open,
        $._collapsed_reference_link_open,
        $._shortcut_link_open,
        $._inline_image_open,
        $._full_reference_image_open,
        $._collapsed_reference_image_open,
        $._shortcut_image_open,
        $._wiki_link_open,

        '[', ']', '(', ')', '<', '>', '"', '\'', '|', '\\',
        $._destination_text,
        $._whitespace,
        $._trailing_spaces,
        $._newline,

        // This is never emitted. With it, queries do not assume that every node has a closing
        // delimiter, and wait for the end of a node before they return its captures.
        $._unclosed,
    ],

    extras: $ => [],

    rules: {
        inline: $ => repeat(choice($._plan, $._element)),
        _content: $ => repeat1($._element),
        _element: $ => choice(
            $._text,
            $.backslash_escape,
            $._entity,
            $.numeric_character_reference,
            $.code_span,
            $.emphasis,
            $.strong_emphasis,
            common.EXTENSION_STRIKETHROUGH ? $.strikethrough : choice(),
            common.EXTENSION_LATEX ? $.latex_block : choice(),
            $.inline_link,
            $.full_reference_link,
            $.collapsed_reference_link,
            $.shortcut_link,
            common.EXTENSION_WIKI_LINK ? $.wiki_link : choice(),
            $.image,
            $.uri_autolink,
            $.email_autolink,
            $.html_tag,
            $.hard_line_break,
            common.EXTENSION_TAGS ? $.tag : choice(),
        ),

        // The external scanner does not know the names of all entities, and it does not have to,
        // since unknown ones are text that does not contain any delimiters.
        //
        // https://spec.commonmark.org/0.31.2/#entity-and-numeric-character-references
        _entity: $ => seq($._maybe_entity_reference, choice($.entity_reference, $._unknown_entity)),
        entity_reference: $ => token(prec(1, common.rules.entity_reference($))),
        _unknown_entity: $ => /&[a-zA-Z0-9]+;/,

        // https://spec.commonmark.org/0.31.2/#code-spans
        code_span: $ => seq(
            alias($._code_span_open, $.code_span_delimiter),
            optional($._text),
            closing(alias($._code_span_close, $.code_span_delimiter), $),
        ),

        // https://spec.commonmark.org/0.31.2/#emphasis-and-strong-emphasis
        emphasis: $ => seq(
            alias($._emphasis_open, $.emphasis_delimiter),
            $._content,
            closing(alias($._emphasis_close, $.emphasis_delimiter), $),
        ),
        strong_emphasis: $ => seq(
            alias($._strong_emphasis_open, $.emphasis_delimiter),
            alias($._second_delimiter, $.emphasis_delimiter),
            $._content,
            closing(seq(
                alias($._strong_emphasis_close, $.emphasis_delimiter),
                alias($._second_delimiter, $.emphasis_delimiter),
            ), $),
        ),

        ...(common.EXTENSION_STRIKETHROUGH ? {
            // https://github.github.com/gfm/#strikethrough-extension-
            strikethrough: $ => choice(
                $._strikethrough,
                seq(
                    alias($._double_strikethrough_open, $.emphasis_delimiter),
                    alias($._strikethrough, $.strikethrough),
                    closing(alias($._double_strikethrough_close, $.emphasis_delimiter), $),
                ),
            ),
            _strikethrough: $ => seq(
                alias($._strikethrough_open, $.emphasis_delimiter),
                $._content,
                closing(alias($._strikethrough_close, $.emphasis_delimiter), $),
            ),
        } : {}),

        ...(common.EXTENSION_LATEX ? {
            latex_block: $ => seq(
                alias($._latex_open, $.latex_span_delimiter),
                repeat(choice($._text, $.backslash_escape)),
                closing(alias($._latex_close, $.latex_span_delimiter), $),
            ),
        } : {}),

        // https://spec.commonmark.org/0.31.2/#links
        inline_link: $ => seq(
            alias($._inline_link_open, '['),
            optional(alias($._content, $.link_text)),
            ']',
            $._resource,
        ),
        full_reference_link: $ => seq(
            alias($._full_reference_link_open, '['),
            optional(alias($._content, $.link_text)),
            ']',
            $.link_label,
        ),
        collapsed_reference_link: $ => seq(
            alias($._collapsed_reference_link_open, '['),
            alias($._content, $.link_text),
            ']',
            '[',
            closing(']', $),
        ),
        shortcut_link: $ => seq(
            alias($._shortcut_link_open, '['),
            alias($._content, $.link_text),
            closing(']', $),
        ),

        // https://spec.commonmark.org/0.31.2/#images
        image: $ => choice(
            seq(
                alias($._inline_image_open, '!'),
                '[',
                optional(alias($._content, $.image_description)),
                ']',
                $._resource,
            ),
            seq(
                alias($._full_reference_image_open, '!'),
                '[',
                optional(alias($._content, $.image_description)),
                ']',
                $.link_label,
            ),
            seq(
                alias($._collapsed_reference_image_open, '!'),
                '[',
                alias($._content, $.image_description),
                ']',
                '[',
                closing(']', $),
            ),
            seq(
                alias($._shortcut_image_open, '!'),
                '[',
                alias($._content, $.image_description),
                closing(']', $),
            ),
        ),

        _resource: $ => seq(
            '(',
            optional($._whitespace),
            optional(seq(
                $.link_destination,
                optional($._whitespace),
                optional(seq($.link_title, optional($._whitespace))),
            )),
            closing(')', $),
        ),
        link_destination: $ => choice(
            seq('<', repeat($._destination_element), closing('>', $)),
            repeat1($._destination_element),
        ),
        _destination_element: $ => choice(
            $._destination_text,
            $.backslash_escape,
            $._entity,
            $.numeric_character_reference,
        ),
        link_title: $ => choice(
            seq('"', repeat($._string_element), closing('"', $)),
            seq('\'', repeat($._string_element), closing('\'', $)),
            seq('(', repeat($._string_element), closing(')', $)),
        ),
        link_label: $ => seq('[', repeat1($._string_element), closing(']', $)),
        _string_element: $ => choice(
            $._text,
            $.backslash_escape,
            $._entity,
            $.numeric_character_reference,
        ),

        ...(common.EXTENSION_WIKI_LINK ? {
            // https://help.obsidian.md/Linking+notes+and+files/Internal+links
            wiki_link: $ => seq(
                alias($._wiki_link_open, '['),
                '[',
                alias($._destination_text, $.link_destination),
                optional(seq('|', alias($._text, $.link_text))),
                ']',
                closing(']', $),
            ),
        } : {}),

        // https://spec.commonmark.org/0.31.2/#hard-line-breaks
        hard_line_break: $ => seq(choice('\\', $._trailing_spaces), $._newline),
    },
});

function closing(delimiter, $) {
    return choice(delimiter, $._unclosed);
}
