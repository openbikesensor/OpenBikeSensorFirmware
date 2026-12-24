import { readFileSync, readdirSync } from "node:fs";
import { ESLint } from "eslint";
import globals from "globals";
import stylelint from "stylelint";
import { HtmlValidate } from "html-validate";

const lint = new ESLint({
  overrideConfigFile: true,
  overrideConfig: [
    {
      languageOptions: { sourceType: "script", globals: { ...globals.browser } },
      rules: {
        "no-undef": "error",
        "no-dupe-keys": "error",
        "no-unreachable": "error",
        "no-const-assign": "error",
        "no-func-assign": "error",
        "no-debugger": "error",
        "no-eval": "error",
      },
    },
  ],
});
const validator = new HtmlValidate({
  rules: {
    "no-dup-id": "error",
    "no-dup-attr": "error",
    "close-order": "error",
    "element-required-attributes": "error",
    "no-implicit-close": "error",
  },
});
const cssRules = {
  "block-no-empty": true,
  "color-no-invalid-hex": true,
  "declaration-block-no-duplicate-properties": true,
  "property-no-unknown": true,
  "unit-no-unknown": true,
};
function errors(file, messages) {
  for (const m of messages) {
    console.error(file, m.line, m.column, m.message ?? m.text);
    process.exitCode = 1;
  }
}
async function script(file, code) {
  const [report] = await lint.lintText(code);
  errors(file, report.messages);
}
const core =
  "const locales={},analyzers={};\n" +
  readdirSync("js")
    .map((f) => readFileSync("js/" + f, "utf8"))
    .join("\n");
await script("app.js", core);
for (const file of [
  "index.html",
  "../tools/ublox-analyzer.html",
  "../tools/obs-track-analyzer.html",
]) {
  const html = readFileSync(file, "utf8").replace("/* @css@ */", readFileSync("css/base.css", "utf8"));
  for (const result of (await validator.validateString(html)).results)
    errors(file, result.messages);
  for (const [, js] of html.matchAll(/<script>([\s\S]*?)<\/script>/gi)) await script(file, js);
  for (const [, code] of html.matchAll(/<style>([\s\S]*?)<\/style>/gi)) {
    const result = await stylelint.lint({ code, config: { rules: cssRules } });
    errors(file, result.results[0].warnings);
  }
}
