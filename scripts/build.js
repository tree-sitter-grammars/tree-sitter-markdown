#!/usr/bin/env node

import { execSync } from "node:child_process";
import { join } from "node:path";

for (const dir of ["tree-sitter-markdown", "tree-sitter-markdown-inline"]) {
  console.log(`building ${dir}`);
  execSync("tree-sitter generate", {
    stdio: "inherit",
    cwd: join(import.meta.dirname, "..", dir)
  });
}
