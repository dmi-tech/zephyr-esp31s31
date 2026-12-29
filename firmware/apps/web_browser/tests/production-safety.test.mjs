import assert from "node:assert/strict";
import { existsSync, readFileSync } from "node:fs";
import { test } from "node:test";
import { fileURLToPath } from "node:url";
import { join } from "node:path";

const browserRoot = fileURLToPath(new URL("..", import.meta.url));
const sourceRoot = join(browserRoot, "src");
const forbiddenSourceFiles = [
  join(sourceRoot, "data", "accounts.ts"),
  join(sourceRoot, "utils", "auth.ts"),
  join(sourceRoot, "components", "LoginForm.tsx"),
  join(sourceRoot, "public", "topology-config.json"),
  join(sourceRoot, "public", "gateway-config.json"),
];
const forbiddenBundleTokens = [
  /demo123/i,
  /admin123/i,
  /user123/i,
  /user234/i,
  /localStorage/,
  /userInfo/,
  /topology-config\.json/,
  /gateway-config\.json/,
];

test("production browser package contains neither demo authentication nor fake topology", () => {
  for (const file of forbiddenSourceFiles) {
    assert.equal(existsSync(file), false, `forbidden source file remains: ${file}`);
  }

  const appSource = readFileSync(join(sourceRoot, "app.tsx"), "utf8");
  const topologySource = readFileSync(
    join(sourceRoot, "service", "dashboardTopologyApi.ts"),
    "utf8",
  );
  assert.doesNotMatch(appSource, /LoginForm|localStorage|userInfo/);
  assert.doesNotMatch(topologySource, /FALLBACK_DASHBOARD_TOPOLOGY|topology-config\.json/);

  const bundlePath = join(browserRoot, "dist", "assets", "app.js");
  assert.equal(existsSync(bundlePath), true, "build the browser package before this test");
  const bundle = readFileSync(bundlePath, "utf8");
  for (const token of forbiddenBundleTokens) {
    assert.doesNotMatch(bundle, token);
  }
});
