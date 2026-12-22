# RK3588 主线 U-Boot MIPI 屏灰屏修复记录

- **修复日期**：2026-12-22
- **问题级别**：Bootloader（SPL 时钟初始化遗漏）
- **涉及仓库/文件**：
  - 修改文件：`/home/poplt/RockChip/u-boot/drivers/clk/rockchip/clk_rk3588.c`
  - 关联受影响内核驱动（无需修改）：`/home/poplt/RockChip/kernel-7.3/drivers/gpu/drm/bridge/synopsys/dw-mipi-dsi2.c`
  - 关联面板驱动（无需修改）：`/home/poplt/RockChip/kernel-7.3/drivers/gpu/drm/panel/panel-ek79007.c`
  - 关联设备树（无需修改）：`/home/poplt/RockChip/kernel-7.3/arch/arm64/boot/dts/rockchip/rk3588-yd588-v2.dts`

---

## 一、问题简述

主线 U-Boot（`evb-rk3588_defconfig`）从 eMMC 启动时，SPL 阶段未触发 `rockchip_rk3588_scru` 的 `probe`，导致安全域 `SBUSCRU (0xfd7d8000)` 中的 **`SPLL`** 停留在复位默认 `24 MHz`（未初始化到 `702 MHz`）。进入 Linux 后，`DSI0` 的系统时钟 `clk_dsihost0`（`SPLL / 2`）实际仅有 `12 MHz`（内核误以为 `351 MHz`），导致 MIPI DSI2 视频输出异常（Data Lane 93.9% 时间停在 LP-11），屏幕表现为背光亮着但灰屏/黑屏。

---

## 二、代码修改（Patch）

文件路径：`/home/poplt/RockChip/u-boot/drivers/clk/rockchip/clk_rk3588.c`

将 `SCRU_BASE` 与 `SBUSCRU_BASE` 宏定义提前到 `rk3588_clk_probe()` 之前，并在 `rk3588_clk_probe()` 的 `#ifdef CONFIG_XPL_BUILD`（SPL 阶段）中无条件将 `SPLL` 初始化为 `SPLL_HZ`（`702 MHz`）：

```diff
diff --git a/u-boot/drivers/clk/rockchip/clk_rk3588.c b/u-boot/drivers/clk/rockchip/clk_rk3588.c
index be401a9fa..e269d4161 100644
--- a/u-boot/drivers/clk/rockchip/clk_rk3588.c
+++ b/u-boot/drivers/clk/rockchip/clk_rk3588.c
@@ -1956,6 +1956,11 @@ static void rk3588_clk_init(struct rk3588_clk_priv *priv)
 		     (ACLK_TOP_S200_SEL_200M << ACLK_TOP_S200_SEL_SHIFT));
 }
 
+#ifdef CONFIG_XPL_BUILD
+#define SCRU_BASE			0xfd7d0000
+#define SBUSCRU_BASE			0xfd7d8000
+#endif
+
 static int rk3588_clk_probe(struct udevice *dev)
 {
 	struct rk3588_clk_priv *priv = dev_get_priv(dev);
@@ -1968,6 +1973,8 @@ static int rk3588_clk_probe(struct udevice *dev)
 			      B0PLL, LPLL_HZ);
 	rockchip_pll_set_rate(&rk3588_pll_clks[B1PLL], priv->cru,
 			      B1PLL, LPLL_HZ);
+	rockchip_pll_set_rate(&rk3588_pll_clks[SPLL], (void *)SBUSCRU_BASE,
+			      SPLL, SPLL_HZ);
 	if (!priv->armclk_enter_hz) {
 		ret = rockchip_pll_set_rate(&rk3588_pll_clks[LPLL], priv->cru,
 					    LPLL, LPLL_HZ);
@@ -2050,8 +2057,6 @@ U_BOOT_DRIVER(rockchip_rk3588_cru) = {
 };
 
 #ifdef CONFIG_XPL_BUILD
-#define SCRU_BASE			0xfd7d0000
-#define SBUSCRU_BASE			0xfd7d8000
 
 static ulong rk3588_scru_clk_get_rate(struct clk *clk)
 {
```

---

## 三、编译与烧录步骤

```bash
# 1. 编译主线 U-Boot（使用标准 BL31 v1.56 + DDR v1.24）
cd /home/poplt/RockChip
./build.sh u-boot

# 输出镜像：/home/poplt/RockChip/output/uboot/u-boot-rockchip.bin

# 2. 开发板进入 Maskrom 后烧录到 eMMC LBA 0x40 并重启
sudo rkdeveloptool db /home/poplt/RockChip/output/diagnostics/lubancat-20261218-2202/rk3588_spl_loader_v1.18.113.bin
sleep 1
sudo rkdeveloptool wl 0x40 /home/poplt/RockChip/output/uboot/u-boot-rockchip.bin
sudo rkdeveloptool rd
```

---

## 四、修复前后实测验证对比

测试固件：原版主线 U-Boot（`DDR v1.24 + 主线 SPL + BL31 v1.56`）+ `Linux 7.3.0-rc4` + `rk3588-yd588-v2.dts`。

| 验证指标 | 修复前（SPL 未配 SPLL） | 修复后（SPL 配 `SPLL=702 MHz`） |
| :--- | :--- | :--- |
| `SPLL` 实际硬件频率 | `24 MHz`（复位默认值） | **`702 MHz`** |
| `clk_dsihost0` 实际硬件频率 | `12 MHz`（内核误报 `351 MHz`） | **`351 MHz`** |
| `DCPHY0_GRF+0x0080` HS 占空比（2000 次采样） | `0x2f0` 占 **6.1%**（`122/2000`），`0x2ff` 占 **93.9%** | `0x2f0` 占 **73.6%**（`1471/2000`），`0x2ff` 占 **26.4%** |
| 理论有效行占空比参考（`1024 / 1354`） | `75.6%`（严重不符） | `75.6%`（高度吻合） |
| 屏幕实际显示 | 背光亮，灰/黑屏 | **正常点亮，Ubuntu 桌面显示清晰稳定** |

---

## 五、后续维护建议

1. 如后续升级主线 U-Boot 版本，检查 `u-boot/drivers/clk/rockchip/clk_rk3588.c` 中是否已将 `SPLL` 初始化移入 `rk3588_clk_probe()`（或 `rk3588_clk_init()`），若上游尚未合入该修复，需继续保留本补丁。
2. 此次排查中临时修改过的 `cru_rk3588.h` 与 `rk3588.c` 均已还原，当前 `u-boot/` 仅保留本最小化修复补丁，可直接 `git commit`。
