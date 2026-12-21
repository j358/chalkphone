import { Link } from 'react-router'

export function NotFound() {
  return (
    <div className="flex flex-col gap-2">
      <h1 className="m-0 text-2xl font-bold">Not found</h1>
      <p className="m-0 text-secondary-foreground">There’s nothing here, or it belongs to another family.</p>
      <Link to="/phones">Go to your phones</Link>
    </div>
  )
}
