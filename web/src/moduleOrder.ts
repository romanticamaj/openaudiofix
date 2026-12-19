/** Execution order shared by selection, scan and fix filters. */
export const ORDER = ["declip", "glitch", "hum", "mouth", "plosive", "denoise", "sibilance", "speech"];
export const rank = (id: string) => ORDER.includes(id) ? ORDER.indexOf(id) : ORDER.length;
