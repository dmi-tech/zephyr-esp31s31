import { defineConfig } from "vite";
import preact from "@preact/preset-vite";
// https://vitejs.dev/config/
export default defineConfig({
  plugins: [preact()],

  resolve: {
    alias: {
      react: "preact/compat",
      "react-dom": "preact/compat",
    },
  },
  server: {
    proxy: {
      "/api/device-config": {
        target: "http://localhost:4000",
        changeOrigin: true,
      },
      "/api": "http://my-esp32.local",
    },
  },
  assetsInclude: ["**/*.csv"],
  // Add specific handling for CSV files
  build: {
    cssCodeSplit: false,
    rollupOptions: {
      plugins: [],
      output: {
        entryFileNames: "assets/app.js",
        chunkFileNames: "assets/[name].js",
        assetFileNames: (assetInfo) =>
          assetInfo.name?.endsWith(".css")
            ? "assets/app.css"
            : "assets/[name][extname]",
      },
    },
  },
});
