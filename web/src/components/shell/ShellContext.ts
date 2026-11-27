import { createContext } from "react";
import type { ModuleInfo } from "../../api";

/** `gpu`: the GPU module state as the app-wide watcher last saw it (null before the first event). */
export const ShellContext = createContext<{ openNav: () => void; gpu?: ModuleInfo | null }>({ openNav: () => {} });
