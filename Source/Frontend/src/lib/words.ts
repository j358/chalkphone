export type Kind = 'phone' | 'contact'

export const words = {
  phone: { one: 'phone', One: 'Phone', many: 'Phones', path: '/phones', your: 'Your phones' },
  contact: { one: 'contact', One: 'Contact', many: 'Contacts', path: '/contacts', your: 'Your contacts' },
} as const
