/// <reference types="vitest/config" />
import { defineConfig } from 'vite'
import react from '@vitejs/plugin-react'
import tailwindcss from '@tailwindcss/vite'
import { fileURLToPath, URL } from 'node:url'

// `npm run dev` proxies /api to the management service (LISTEN, default 8095), so the session cookie is
// same-origin exactly as in production, where the service serves the built files itself (STATIC_DIR).
export default defineConfig({
  plugins: [react(), tailwindcss()],
  resolve: { alias: { '@': fileURLToPath(new URL('./src', import.meta.url)) } },
  server: {
    proxy: { '/api': process.env.API_URL ?? 'http://127.0.0.1:8095' },
  },
  build: { sourcemap: false },
  test: { environment: 'node' },
})
