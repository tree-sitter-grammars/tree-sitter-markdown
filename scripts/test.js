#!/usr/bin/env node

import { execSync } from "node:child_process";
import { join } from "node:path";

const parsers = ["tree-sitter-markdown", "tree-sitter-markdown-inline"];

for (const dir of parsers) {
  console.log(`testing ${dir}`);
  try {
    execSync("tree-sitter test", {
      stdio: "inherit",
      cwd: join(import.meta.dirname, "..", dir)
    });
  } catch(error) {
    process.exitCode |= parsers.indexOf(dir) + 1;
  }
}
