#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// HypervisorDetect.h — 轻量虚拟机检测
//
// CPUID leaf 1, ECX bit 31 为「Hypervisor Present」标准位，VMware / VirtualBox /
// Hyper-V / QEMU 等主流虚拟化平台在 guest 内均会置位。
//
// 用途：VM 增强工具（VMware Tools / Guest Additions / Integration Services）通过
// SendInput 桥接主机输入，USER32 会给这些事件打上 LLMHF_INJECTED / LLKHF_INJECTED。
// 钩子据此放行 guest 内非自身补发的注入事件，同时保持物理机上的严格过滤行为不变。
// ─────────────────────────────────────────────────────────────────────────────

#if defined(_M_X64) || defined(_M_IX86)
#include <intrin.h>
#endif

namespace tools3000::core::utils {

inline bool isHypervisorPresent() noexcept {
#if defined(_M_X64) || defined(_M_IX86)
    static const bool s_present = []() noexcept {
        int regs[4]{};
        __cpuid(regs, 1);
        return (static_cast<unsigned int>(regs[2]) & (1u << 31)) != 0;
    }();
    return s_present;
#else
    return false;
#endif
}

}  // namespace tools3000::core::utils
