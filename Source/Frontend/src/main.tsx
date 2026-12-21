import { StrictMode } from 'react'
import { createRoot } from 'react-dom/client'
import { MutationCache, QueryCache, QueryClient, QueryClientProvider } from '@tanstack/react-query'
import { RouterProvider } from 'react-router'
import { ApiError } from '@/lib/api'
import { router } from '@/router'
import './index.css'

// No "who am I" call: a 401 from any request means the session has gone, so go and sign in, then come back.
function onError(e: unknown) {
  if (e instanceof ApiError && e.status === 401 && !location.pathname.startsWith('/sign-in')) {
    queryClient.clear()
    void router.navigate(`/sign-in?next=${encodeURIComponent(location.pathname)}`)
  }
}

const queryClient = new QueryClient({
  queryCache: new QueryCache({ onError }),
  mutationCache: new MutationCache({ onError }),
  defaultOptions: {
    queries: { retry: (n, e) => !(e instanceof ApiError && e.status > 0 && e.status < 500) && n < 2 },
  },
})

createRoot(document.getElementById('root')!).render(
  <StrictMode>
    <QueryClientProvider client={queryClient}>
      <RouterProvider router={router} />
    </QueryClientProvider>
  </StrictMode>,
)
