# RK3588 主线 U-Boot 引导 Linux 7.3 MIPI 屏灰屏故障排查与根因分析报告

- **日期**：2026-12-22
- **平台**：Rockchip RK3588（YD588-V2 开发板，16 GiB LPDDR4X，eMMC 启动）
- **面板**：EK79007（1024×600，4-Lane MIPI DSI2 Video Burst 模式，`panel-ek79007`）
- **内核**：Linux 7.3.0-rc4（`kernel-7.3` + `rk3588-yd588-v2.dts`）
- **对比基线**：
  - 正常基线：鲁班猫 U-Boot 2017.09（`DDR v1.18 + SPL v1.13 + BL31 v1.48 + OP-TEE v1.19`）
  - 故障对象：主线 U-Boot 2026.10-rc5（`evb-rk3588_defconfig`，`DDR v1.24 + 主线 SPL + BL31 v1.56`）
- **结论一句话**：**主要问题 100% 在主线 U-Boot（SPL 阶段）**，内核与面板驱动均无问题。问题文件为：
  - `/home/poplt/RockChip/u-boot/drivers/clk/rockchip/clk_rk3588.c`

---

## 一、故障现象与迷惑性表象

同一份 `Image-7.3.0-rc4` + `rk-kernel.dtb` + Ubuntu 26.10 根文件系统：

| 引导器 | 屏幕现象 |
| :--- | :--- |
| 鲁班猫 U-Boot 2017.09 | 正常点亮，显示 Ubuntu GNOME 桌面 |
| 主线 U-Boot（`evb-rk3588_defconfig`） | **背光亮着，但一直灰屏/黑屏** |

### 为什么这个问题极具迷惑性？
在主线 U-Boot 引导进入 Linux 后，几乎所有常规软件和静态硬件检查都显示“完全正常”：
1. **鲁班猫 U-Boot 本身并未在 U-Boot 阶段亮屏**（日志提示 `can't found rockchip,drm-logo, use rockchip,fb-logo`），真正点亮屏幕的是 Linux 内核；
2. **面板上电、复位、背光全部正常**：
   - `mipi_dsi0_power (GPIO1_PD2)` 高电平，`reset (GPIO1_PA4)` 高电平（已释放）；
   - `backlight-dsi0` 亮度 `255/255`，`pwm2 (fd8b0020.pwm / gpio0-20)` 已使能 `25000/25000 ns`；
3. **MIPI LP 双向通信完全正常**：
   - `panel-ek79007` 的初始化序列（`0x80~0x86`、`0x11`、`0x29`）全部在 `LP 1` 下发送成功；
   - BTA 反向回读 `0x0a=0x00, 0xb0=0x00, 0xb1=0x01` 与鲁班猫下完全一致；
4. **DRM / VOP2 / DSI2 / DCPHY0 静态状态全绿**：
   - `DSI2 (0xfde20000)`：`MODE_STATUS = 0x3`（Video Mode），`CORE_STATUS = 0x0303`（IPI 与 CORE 正在传输），`0x400~0x460` 全部中断错误位为 `0`；
   - `DCPHY0 (0xfeda0000)`：PLL 锁定 `344.452 MHz`，Clock Lane 与 4 条 Data Lane 全部为 `0x3`（ENABLE + READY）；
   - `VOP2 (0xfdd90000)`：帧中断实测精确为 **`59.98 Hz`**；
   - `clk_summary` 中显示的 `spll = 702 MHz`、`clk_dsihost0 = 351 MHz`、`dclk_vop2 = 51.652 MHz` 看起来完全正常。

---

## 二、排查过程与排除清单（二分法实证）

为了让排查零猜测，我们对鲁班猫 U-Boot 与主线 U-Boot 做了全量静态寄存器 `diff` 与逐项对照实验：

| 排查项 | 实验/对比方法 | 结果 | 结论 |
| :--- | :--- | :--- | :--- |
| 1. `V0PLL` 未初始化 | 检查 `clk_summary` | 鲁班猫下 `v0pll` `enable_cnt=0`，`dclk_vop2` 走 `gpll/23` | **排除** |
| 2. `CPLL` 差异（`1500 MHz` vs `1188 MHz`） | 临时修改 `u-boot/arch/arm/include/asm/arch-rockchip/cru_rk3588.h` 中 `CPLL_HZ = 1188 * MHz`，使 `pclk_dsihost0=79.2MHz`、`aclk_vop=425MHz` 与鲁班猫完全一致 | 依然背光亮但黑/灰屏 | **排除** |
| 3. 15 个硬件模块全量静态寄存器 `diff` | 板端脚本对比 `VOP_GRF / SYS_GRF / PMU1_GRF / DCPHY0_GRF / PMU1_IOC / PMU2_IOC / BUS_IOC / VCCIO14 / VCCIO35 / VCCIO6 / PMU1CRU / CRU_SEL / CRU_GATE_RST / DSI2 / DCPHY0 / VOP2 / RK806 / GPIO0~3`（752 个非零寄存器） | 全部显示相关静态配置寄存器逐比特一致 | **排除常规静态寄存器配置遗漏** |
| 4. `VOP_QOS / PMU1CRU / SYS_GRF_SOC_CON6` | 在 `u-boot/arch/arm/mach-rockchip/rk3588/rk3588.c` 补齐鲁班猫 SDK 的 3 处初始化 | 依然灰屏 | **排除** |
| 5. `BL31 / DDR / OP-TEE` 底包差异 | 将鲁班猫的 `DDR v1.18 + BL31 v1.48 + OP-TEE v1.19` 封装进主线 U-Boot 并确认 `psci: Trusted OS migration not required` | 依然灰屏 | **排除底包固件差异** |
| 6. 面板上电稳定延时 | 在主线 U-Boot 下电源稳定 104 秒后停 `gdm3` 并开关 `fb0/blank`，强制重跑 `ek79007_prepare()` | 依然黑/灰屏 | **排除上电时序问题** |
| 7. **动态采样 `DCPHY0_GRF+0x0080`（4 条 Data Lane 实时 HS/LP 状态）** | 连续采样 2000 次，统计 `0x2f0`（HS 发送）与 `0x2ff`（LP-11 停止态）占比 | **鲁班猫：~80% HS；主线 U-Boot：仅 6.1% HS（93.9% 卡在 LP-11）！** | **核心突破口！直接锁定真实物理异常！** |

---

## 三、真正根因（完整技术链路）

### 1. 问题文件与精确代码位置
- **根本问题文件**：`/home/poplt/RockChip/u-boot/drivers/clk/rockchip/clk_rk3588.c`
  - 原有代码仅在 `rk3588_scru_clk_probe()`（第 2129~2139 行）中配置 `SPLL = 702 MHz`：
    ```c
    static int rk3588_scru_clk_probe(struct udevice *dev)
    {
        int ret;
        ret = rockchip_pll_set_rate(&rk3588_pll_clks[SPLL],
                                    (void *)SBUSCRU_BASE, SPLL, SPLL_HZ);
        ...
    }
    ```
  - 而在 SPL 阶段的主时钟初始化函数 `rk3588_clk_probe()`（第 1959~1995 行）中，只初始化了 `B0PLL`、`B1PLL`、`LPLL`、`CPLL`、`GPLL`，**没有初始化 `SPLL`**。

### 2. 为什么 eMMC 启动必现，而 SD 卡启动可能不复现？
- `rk3588_scru_clk_probe()` 挂载在 `rk3588_scmi_spl_glue`（`arm,scmi-smc`）下，采用按需 probe 机制；
- 只有当 SPL 阶段访问 **SD 卡（`mmc@fe2c0000`）** 并请求 `SCMI_CCLK_SD` 时，U-Boot DM 才会 probe `rockchip_rk3588_scru` 并把 `SPLL` 设到 `702 MHz`；
- 你的板子直接从 **eMMC（`mmc@fe2e0000`）** 启动（日志：`Trying to boot from MMC1`），eMMC 走普通 CRU 时钟，**从未触发 `rockchip_rk3588_scru` 的 probe**；
- `SPLL` 位于安全域 `SBUSCRU (0xfd7d8000)`，只能在 SPL（安全态）直接配置。SPL 跳过它后，**`SPLL` 硬件寄存器一直停留在上电复位默认值 `24 MHz`**！

### 3. 为什么会打垮 MIPI DSI2 且伪装成“低功耗模式问题”？
相关内核驱动路径：
- `/home/poplt/RockChip/kernel-7.3/drivers/gpu/drm/bridge/synopsys/dw-mipi-dsi2.c`
- `/home/poplt/RockChip/kernel-7.3/drivers/clk/rockchip/clk-rk3588.c`

硬件因果链如下：
1. RK3588 的 `DSI0` 系统时钟 `clk_dsihost0`（即 `dw-mipi-dsi2` 的 `sys_clk`）固定派生自 **`SPLL / 2`**；
2. 进入 Linux 后，非安全态无法直接读取 `SBUSCRU` 的 PLL 寄存器，内核（及 SCMI）按预设值误报 `spll = 702 MHz`、`clk_dsihost0 = 351 MHz`；
3. **硬件真实频率**：`SPLL = 24 MHz` → **`clk_dsihost0 = 12 MHz`**，比内核以为的 `351 MHz` **慢了 29.25 倍**！
4. `dw-mipi-dsi2.c` 拿着错误的 `351 MHz` 计算了两个关键寄存器：
   - `PHY_LPTX_CLK_DIV = DIV_ROUND_UP(351, 40) = 9` → 实际 LP Escape 时钟变为 `12 MHz / 18 ≈ 667 kHz`（虽慢但仍在 MIPI LP 容限内，因此**低速 DCS 写入和 BTA 回读竟然全都成功了**）；
   - `DSI2_PHY_SYS_RATIO_MAN_CFG = (phy_hsclk << 16) / 351 MHz = 0xfae`（与真实 `12 MHz` 偏差 29 倍），且 DSI2 内部 Video Mode 状态机工作在仅 `12 MHz` 的 `sys_clk` 上；
5. 结果：虽然 VOP2 以精确的 `59.98 Hz` 推送像素，但 DSI2 视频状态机因 `sys_clk` 过慢彻底失步，每行只能在极短窗口发出 HS 信号，实测 `DCPHY0_GRF+0x0080` 的 HS 发送占空比暴跌至 **6.1%**，**93.9% 的时间都停在 LP-11 低功耗态**——这也完美解释了为什么你最初直觉怀疑“和低功耗 MIPI 模式有关系”！

---

## 四、给未来调试的经验沉淀（学习要点）

1. **静态寄存器全同 ≠ 动态硬件行为相同**：
   - 当所有配置寄存器逐比特一致却表现不同时，一定要查**动态状态寄存器**（如 `DCPHY0_GRF+0x0080` 采样占空比、VOP2 中断频率）以及**非安全态读不到的安全域时钟/寄存器**（如 RK3588 的 `SBUSCRU` / `SPLL`）。
2. **`clk_summary` 不是绝对真理**：
   - 涉及安全域（`SCMI` / `SBUSCRU`）或固定频率假设的时钟，`clk_summary` 显示的只是软件缓存/预设值，如果前置 Bootloader（SPL）漏初始化了硬件 PLL，内核完全察觉不到。
3. **主线 U-Boot 移植到 eMMC-only 板子时的经典坑**：
   - 很多上游驱动把芯片级安全时钟初始化藏在某个外设（如 SDMMC）的 `probe()` 里，切到 eMMC 启动时容易漏跑，芯片级必需 PLL（如 RK3588 的 `SPLL`）必须在 `rk3588_clk_probe()`（SPL 阶段）无条件初始化。
