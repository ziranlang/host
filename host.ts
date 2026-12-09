/** Bind a provider already registered by the embedding host. Import the
 * provider's own module for automatic target-specific provider discovery. */
export const service = native("host.service") as (
  name: string
) => (request: string) => string | undefined;

export const valueService = native("host.valueService") as (
  name: string
) => (request: unknown) => unknown;
