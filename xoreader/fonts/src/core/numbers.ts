/** Rounds to the nearest whole number, and x.5 to the even one, as Python does. */
export function roundEven(value: number): number {
  const floor = Math.floor(value)
  const rest = value - floor
  return rest > 0.5 || (rest === 0.5 && floor % 2 !== 0) ? floor + 1 : floor
}

/** A value for a signed byte. */
export const int8 = (value: number) => Math.max(-128, Math.min(127, value))
