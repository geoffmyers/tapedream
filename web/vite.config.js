import { rmSync } from 'node:fs';
import { join } from 'node:path';
import { defineConfig } from 'vite';

// The plugin build (`vite build --mode plugin`, npm run build:plugin) is the same sources as the browser build:
// main.js picks the host at runtime (window.__JUCE__ exists only inside the plugin's WebView). It differs only in
// where it writes and in what it leaves out: the plugin has its own engine, so the WASM and the browser-only test
// phrases stay out of the bundle that gets embedded in the Audio Unit.
const pluginPrune = (outDir) => ({
  name: 'tapedream-plugin-prune',
  apply: 'build',
  closeBundle() {
    for (const f of ['tapedream.wasm', 'test-midi', '_headers']) rmSync(join(outDir, f), { recursive: true, force: true });
  },
});

// The plugin page is loaded from the plug-in's own resource provider: nothing else may run or load in it. (The browser
// build gets its policy from web/public/_headers instead (the Cloudflare Worker), where it can also forbid framing.)
// OFF by default for 0.1.0: WebKit's matching of 'self' for the WebView's custom resource scheme is not verified in
// Logic yet, and a mismatch would leave the editor blank. The page is static and bundled and its navigation is locked
// (Editor.cpp), so this is defence in depth only. Turn it on with TAPEDREAM_PLUGIN_CSP=1 once a Logic check passes.
const PLUGIN_CSP_ON = process.env.TAPEDREAM_PLUGIN_CSP === '1';
const PLUGIN_CSP = "default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self'; connect-src 'self'; base-uri 'none'; form-action 'none'; object-src 'none'";
const pluginCsp = () => ({
  name: 'tapedream-plugin-csp',
  apply: 'build',
  transformIndexHtml: (html) => html.replace('<meta charset="utf-8">', `<meta charset="utf-8">\n  <meta http-equiv="Content-Security-Policy" content="${PLUGIN_CSP}">`),
});

// Relative base: the page works from any path (a subdomain root, a folder, the plugin's local WebView).
export default defineConfig(({ mode }) => {
  const plugin = mode === 'plugin';
  return {
    base: './',
    build: {
      target: 'es2022',
      assetsInlineLimit: 0, // the worklet must stay a real file: addModule() needs a URL it can fetch
      sourcemap: false,
      outDir: plugin ? 'dist-plugin' : 'dist',
    },
    plugins: plugin ? [pluginPrune('dist-plugin'), ...(PLUGIN_CSP_ON ? [pluginCsp()] : [])] : [],
    server: { host: '127.0.0.1', port: 5173 },
    preview: { host: '127.0.0.1', port: 4173, strictPort: true },
  };
});
