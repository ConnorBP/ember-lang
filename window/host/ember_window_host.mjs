// ember_window_host.mjs - the entry of the browser host (plan_EMBER_WINDOW.md section 9, C). It exports the names of ember_window_host.d.ts and nothing
// else; the rest lies beside it. Written within the rules of window/tools/bundle.mjs: the build puts all of it into one file.
export { mountHost } from './host.mjs';
export { viewBox, toLogical, planFrame } from './view.mjs';
