import { useQuery } from '@tanstack/react-query'
import { api } from '@/lib/api'

export const MAX_NAME = 40

/**
 * This household's names (FR-MGT-019). `label` is what the app shows for an account in running text: its
 * name, or its number where the household hasn't named it (FR-MGT-012).
 */
export function useNames() {
  const q = useQuery({ queryKey: ['names'], queryFn: api.names, staleTime: 60_000 })
  const map = q.data?.names ?? {}
  return {
    locked: q.data?.locked ?? false,
    name: (number: string): string | undefined => map[number],
    label: (number: string): string => map[number] ?? number,
  }
}
