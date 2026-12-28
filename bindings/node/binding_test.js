import assert from "node:assert";
import { test } from "node:test";
import Parser from "tree-sitter";

test("can load block grammar", async () => {
  const parser = new Parser();
  await assert.doesNotReject(async () => {
    const { default: language } = await import("./index.js");
    parser.setLanguage(language);
  });
});

test("can load inline grammar", async () => {
  const parser = new Parser();
  await assert.doesNotReject(async () => {
    const { default: language } = await import("./inline.js");
    parser.setLanguage(language);
  });
});
