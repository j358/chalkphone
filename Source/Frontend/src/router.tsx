import { createBrowserRouter, Navigate } from 'react-router'
import { AppShell } from '@/components/AppShell'
import { AccountPage } from '@/pages/AccountPage'
import { AccountsPage } from '@/pages/AccountsPage'
import { LinksPage } from '@/pages/LinksPage'
import { NotFound } from '@/pages/NotFound'
import { PhoneSetupPage } from '@/pages/PhoneSetupPage'
import { SharePage } from '@/pages/SharePage'
import { SignIn } from '@/pages/SignIn'
import { Welcome, WelcomeCode } from '@/pages/Welcome'

export const router = createBrowserRouter([
  { path: '/sign-in', element: <SignIn /> },
  { path: '/welcome', element: <WelcomeCode /> },
  { path: '/welcome/:code', element: <Welcome /> },
  {
    element: <AppShell />,
    children: [
      { index: true, element: <Navigate to="/phones" replace /> },
      { path: '/phones', element: <AccountsPage kind="phone" /> },
      { path: '/phones/:number', element: <AccountPage kind="phone" /> },
      { path: '/phones/:number/setup', element: <PhoneSetupPage /> },
      { path: '/contacts', element: <AccountsPage kind="contact" /> },
      { path: '/contacts/:number', element: <AccountPage kind="contact" /> },
      { path: '/links', element: <LinksPage /> },
      { path: '/share/:code', element: <SharePage /> },
      { path: '*', element: <NotFound /> },
    ],
  },
])
