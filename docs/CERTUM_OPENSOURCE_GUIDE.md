# OpenXR-SimGoggles 开源发布 + Certum 开源个人证书（€49/年）实操手册

本手册专为个人开发者申请 **Certum Open Source Code Signing in the Cloud（SimplySign 云签名版，€49/年）** 并给 `OpenXR-SimGoggles.dll` 打正式数字签名而写。

---

## 第一步：把项目公开推到 GitHub（100% 满足 Certum 开源审核要求）

Certum 审核员会点开你的 GitHub 仓库核对 **3 件事**：
1. 仓库必须是 **Public（公开）**，包含真实可编译源码和标准开源协议（本项目已配 **MIT License**）；
2. 仓库首页 `README.md`、`LICENSE` 及 GitHub 个人主页的 **显示名称（Name）**，**必须与你提交给 Certum 实名认证的本人护照/身份证姓名（拼音一致）能对得上**；
3. 项目明确是非商业开源项目。

> **重要提醒**：在把本仓库推送到公开 GitHub 前，请先在 GitHub 个人资料里填上你的实名拼音（如 `San Zhang`），并在 `LICENSE` 和 `README.md` 底部写上 `Maintainer: <你的实名拼音>`，避免 Certum 审核卡壳。

---

## 第二步：购买 Certum 开源云签名证书（SimplySign 版）

1. 打开 Certum 官网开源代码签名页面：`https://shop.certum.eu/open-source-code-signing-in-the-cloud.html`
   - 认准 **in the Cloud (SimplySign)** 版本（**€49**，无需买实体读卡器和物理卡）。
2. 下单支付（支持 Visa / Mastercard / PayPal）。
3. 支付后进入 Certum 后台激活证书，准备 **3 份审核材料**：
   - **身份证明**：护照（最顺畅，英文拼音直接匹配）或身份证正反面 + 人脸/手持核验；
   - **地址证明**：近 3 个月内带本人姓名与住址的银行账单 / 信用卡账单 / 水电煤宽带账单（PDF 或清晰照片）；
   - **公开开源项目链接**：填 `https://github.com/<你的用户名>/OpenXR-SimGoggles`。
4. 审核时间通常为 **1 ~ 5 个工作日**（材料齐全一般 1 ~ 3 天下证）。

---

## 第三步：电脑安装 SimplySign 并一键签名

下证后，在手机和 Windows 电脑分别安装 **Certum SimplySign**：
1. 手机装 **SimplySign** App 绑定动态令牌；
2. Windows 电脑装 **SimplySign Desktop** 并登录（登录后证书会自动映射进 Windows 当前用户证书存储区）；
3. 打开 PowerShell，进入本仓库根目录，一键签名 + 打时间戳 + 核验：

```powershell
.\build.bat
.\scripts\sign_certum.ps1
```

看到 `PowerShell Status: Valid | Signer: CN=Open Source Developer, ...` 且时间戳服务器 `http://time.certum.pl/` 验证通过，即代表签名成功！

> 只要打上了时间戳，哪怕 1 年后证书过期不再续费，**已经签好的 `OpenXR-SimGoggles.dll` 依然永久有效**。

---

## 第四步：安装 OpenXR Layer 并在 iRacing 离线验证

1. **右键以管理员身份打开 PowerShell**，注册 OpenXR Layer：
   ```powershell
   .\scripts\install_layer.ps1
   ```
   （脚本会自动校验 DLL 签名有效，并把配置文件放到 `%LOCALAPPDATA%\OpenXR-SimGoggles\simgoggles.ini`；默认仅对 `iRacingSim64DX11.exe` 生效，**AMS2 与其他游戏 100% 零开销直通不受任何影响**。）
2. 先用 `build\SimGoggles-CLI.exe status` 确认输出：
   - `DLL Signed    : YES (Trusted Authenticode)`
   - `iRacing Guard : ACTIVE`
3. 进 iRacing **离线测试赛（Test Drive）** 启动 VR：
   - 若正常进入驾驶舱且上下/外侧呈现干净的护目镜黑边、中心清晰度与原生 1:1 一致，即代表 **已顺利通过 iRacing EAC 防作弊放行！**
   - 此时可把 `rendererDX11OpenXR.ini` 的 `ResolutionScalePct` 从 `90` 试着拉回 **`100`**，白嫖原生 100% 锐度。
4. 随时支持**车内热调** `%LOCALAPPDATA%\OpenXR-SimGoggles\simgoggles.ini` 里的 `fov_up_pct`、`fov_down_pct`、`fov_outer_pct`、`turbo_mode`（约 0.7 秒自动生效，无需重启游戏）。
5. 如需一键彻底卸载：
   ```powershell
   .\scripts\uninstall_layer.ps1 -RemoveFiles
   ```
