import { defineConfig } from 'vite';

// Relative base: the page works from any path (a subdomain root, a folder, the plugin's local WebView).
export default defineConfig({
  base: './',
  build: {
    target: 'es2022',
    assetsInlineLimit: 0, // the worklet must stay a real file: addModule() needs a URL it can fetch
    sourcemap: false,
  },
  server: { host: '127.0.0.1', port: 5173 },
  preview: { host: '127.0.0.1', port: 4173, strictPort: true },
});
