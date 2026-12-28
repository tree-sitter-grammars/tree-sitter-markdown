import { readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";

const root = fileURLToPath(new URL("../..", import.meta.url));

const binding = typeof process.versions.bun === "string"
  // Support `bun build --compile` by being statically analyzable enough to find the .node file at build-time
  ? await import(`${root}/prebuilds/${process.platform}-${process.arch}/tree-sitter-markdown.node`)
  : (await import("node-gyp-build")).default(root);

for (const [language, dir] of [[binding, "tree-sitter-markdown"], [binding.inline, "tree-sitter-markdown-inline"]]) {
  language.nodeTypeInfo = JSON.parse(readFileSync(`${root}/${dir}/src/node-types.json`, "utf8"));

  for (const [prop, file] of [["HIGHLIGHTS_QUERY", "highlights.scm"], ["INJECTIONS_QUERY", "injections.scm"]]) {
    Object.defineProperty(language, prop, {
      configurable: true,
      enumerable: true,
      get() {
        delete language[prop];
        try {
          language[prop] = readFileSync(`${root}/${dir}/queries/${file}`, "utf8");
        } catch { }
        return language[prop];
      }
    });
  }
}

export default binding;
