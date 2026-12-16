import react from '@vitejs/plugin-react'
import { defineConfig } from 'vite'

// `npm run dev` expects a core on this address; open http://localhost:5173/#token=... with its token.
const core = process.env.TC_CORE ?? 'http://127.0.0.1:7117'

export default defineConfig({
  plugins: [react()],
  server: { proxy: { '/api': { target: core, ws: true, changeOrigin: true } } },
})
