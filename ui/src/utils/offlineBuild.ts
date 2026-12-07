/**
 * 离线构建标志。
 * 由 Vite 在构建时注入（环境变量 TOOLS3000_OFFLINE_BUILD=1）。
 * 前端据此隐藏所有在线相关选项；C++ 侧同时有 TOOLS3000_OFFLINE_BUILD 宏做硬守卫。
 */
export const IS_OFFLINE_BUILD: boolean = __TOOLS3000_OFFLINE_BUILD__
