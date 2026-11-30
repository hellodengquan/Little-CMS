# LittleCMS 多配置文件链接的黑点补偿（BPC）源码分析报告

> 分析对象：本仓库 lcms2 源码（`src/cmscnvrt.c`、`src/cmssamp.c`、`src/cmsxform.c`、`include/lcms2.h`）
> 主题：多配置文件链接（multi-profile linking）时黑点补偿落在哪一段、输入/打样/输出 profile 的意图组合如何影响补偿行为。

---

## 1. 核心结论（TL;DR）

1. **补偿的物理位置**：黑点补偿不是全局一次性施加的，而是被实现为一个 **XYZ 空间中的 3×3 对角矩阵 + 偏移**（`cmsStageAllocMatrix`），由 `AddConversion()` 插入在**每一个"进入输出方向 profile 的 PCS 边界"上**——即位于前一个 profile 的 PCS 出口与当前 profile 的输出 LUT（B2A）之间。
2. **补偿的触发单位**：是否补偿由**逐 profile 的 `BPC[i]` 数组**控制，且只在当前 profile 被用作**输出方向**（`lIsInput == FALSE` 且非 devicelink）时才会计算（`DefaultICCintents()` 中唯一的 `ComputeConversion()` 调用点，`cmscnvrt.c:609`）。
3. **补偿的参考输出**：每一段边界上的补偿都是**成对（pairwise）**计算的——源侧取 `hProfiles[i-1]` 的黑点（`cmsDetectBlackPoint`），目标侧取 `hProfiles[i]` 的黑点（`cmsDetectDestinationBlackPoint`）。同一暗阶穿过多段边界时被逐段重缩放，整体效果是把输入黑点逐级"接力"映射到**最终输出 profile 的目标黑点**。
4. **打样（proofing）是特例**：`cmsCreateProofingTransformTHR()` 显式构造 `BPC[4] = {DoBPC, DoBPC, 0, 0}`，补偿只落在 **输入 → 打样 profile 这一段**；打样 → 最终输出这一段被刻意**关闭**补偿，以便在最终设备上忠实模拟被打样设备的黑点和暗阶。

---

## 2. 源码结构总览

| 功能 | 函数 | 位置 |
|---|---|---|
| 链接入口、BPC 标志清洗 | `_cmsLinkProfiles()` | `src/cmscnvrt.c:1123` |
| 默认链接主循环 | `DefaultICCintents()` | `src/cmscnvrt.c:511` |
| 计算单层转换（BPC / 绝对色度） | `ComputeConversion()` | `src/cmscnvrt.c:353` |
| BPC 矩阵数学 | `ComputeBlackPointCompensation()` | `src/cmscnvrt.c:169` |
| 把矩阵插入管线（处理 Lab/XYZ 边界） | `AddConversion()` | `src/cmscnvrt.c:421` |
| 空层判定（跳过恒等矩阵） | `IsEmptyLayer()` | `src/cmscnvrt.c:329` |
| 源侧黑点检测 | `cmsDetectBlackPoint()` | `src/cmssamp.c:241` |
| 目标侧黑点检测（Adobe 算法） | `cmsDetectDestinationBlackPoint()` | `src/cmssamp.c:402` |
| 打样变换的意图/BPC 组合 | `cmsCreateProofingTransformTHR()` | `src/cmsxform.c:1372` |
| 多 profile 扩展变换 | `cmsCreateExtendedTransform()` | `src/cmsxform.c:1121` |

---

## 3. 补偿矩阵的数学定义

`ComputeBlackPointCompensation()`（`cmscnvrt.c:169-200`）把 BPC 实现为 **XYZ 空间中的线性缩放 ax + b**，约束条件为：

```
[m]·BPin + off = BPout      （输入黑点映射到输出黑点）
[m]·D50  + off = D50        （白点/介质白保持不动）
```

逐分量求解（`cmscnvrt.c:183-198`）：

```
a = (BPout − D50) / (BPin − D50)
b = −D50 · (BPout − BPin) / (BPin − D50)
```

生成的矩阵是对角阵 `diag(ax, ay, az)` 加偏移 `(bx, by, bz)`。偏移随后按 PCS 编码归一化（`off /= MAX_ENCODEABLE_XYZ`，`cmscnvrt.c:411-413`，`MAX_ENCODEABLE_XYZ = 1.999969482421875`，`lcms2_internal.h:71`）。

若两侧黑点完全相等则不生成矩阵（`cmscnvrt.c:395-398`）；若矩阵接近恒等（与单位阵 + 零偏移的绝对差之和 < 0.002），`IsEmptyLayer()` 会阻止插入该级（`cmscnvrt.c:347`）。

---

## 4. 链接主循环：补偿落在哪一段

### 4.1 方向判定

`DefaultICCintents()`（`cmscnvrt.c:537-624`）逐个 profile 链接：

- `i == 0` 且非 devicelink/abstract → 强制为**输入方向**（`lIsInput = TRUE`，`cmscnvrt.c:546-548`）；
- 其余 profile：当前空间不是 PCS（XYZ/Lab）则为输入方向，否则为**输出方向**（`cmscnvrt.c:551-553`）。

### 4.2 唯一的补偿插入点

```c
// cmscnvrt.c:597-612（简化）
if (lIsInput) {
    Lut = _cmsReadInputLUT(hProfile, Intent);        // 输入方向：无 BPC
}
else {
    Lut = _cmsReadOutputLUT(hProfile, Intent);       // 输出方向
    ComputeConversion(i, hProfiles, Intent, BPC[i], AdaptationStates[i], &m, &off);  // ← 唯一计算点
    AddConversion(Result, CurrentColorSpace, ColorSpaceIn, &m, &off);                // ← 插入边界段
}
cmsPipelineCat(Result, Lut);                          // 然后才拼接当前 profile 的 LUT
```

**关键事实**：`ComputeConversion()` 以索引 `i` 计算 `hProfiles[i-1] → hProfiles[i]` 的转换层，且只在**输出方向分支**被调用。因此：

- `BPC[0]` 永远不生效（第一个 profile 必为输入方向）；
- `BPC[i]`（i ≥ 1）控制的是**第 i−1 个 profile 的 PCS 出口 → 第 i 个 profile 的 PCS 入口**这一段边界；
- 矩阵级被插入在当前 profile 的输出 LUT **之前**，即暗阶先被重缩放、再进入 B2A 查找表。

### 4.3 矩阵在 PCS 边界上的落点（XYZ 锚定）

`AddConversion()`（`cmscnvrt.c:421-487`）按两侧 PCS 类型包裹矩阵，**矩阵永远工作在 XYZ 空间**：

| 边界类型 | 插入的级序列 |
|---|---|
| XYZ → XYZ | `Matrix` |
| XYZ → Lab | `Matrix` → `XYZ2Lab` |
| Lab → XYZ | `Lab2XYZ` → `Matrix` |
| Lab → Lab | `Lab2XYZ` → `Matrix` → `XYZ2Lab` |

这保证了无论 PCS 是 Lab 还是 XYZ，补偿语义一致：在 XYZ 中把源黑点线性拉伸到目标黑点、白点锚定 D50。

### 4.4 BPC 标志的清洗规则

`_cmsLinkProfiles()`（`cmscnvrt.c:1140-1156`）在进入链接前修正 `BPC[]`：

- **绝对色度意图**（`INTENT_ABSOLUTE_COLORIMETRIC`）：强制 `BPC[i] = FALSE`（该意图走 `ComputeAbsoluteIntent()` 白点缩放分支，与 BPC 互斥，`cmscnvrt.c:368-383`）；
- **v4 profile + 感知/饱和度意图**：强制 `BPC[i] = TRUE`（遵循 Adobe 文档：v4 感知/饱和度总是施加 BPC）；
- devicelink / abstract profile 不施加 BPC（走 `_cmsReadDevicelinkLUT()` 分支，不调用 `ComputeConversion()`；abstract 且 `i > 0` 时例外，见 `cmscnvrt.c:583-584`）。

---

## 5. 黑点检测：源侧与目标侧的不对称

补偿两端使用**两个不同的检测函数**，这是理解"参考输出"的关键：

### 5.1 源侧：`cmsDetectBlackPoint()`（`cmssamp.c:241`）

- 仅接受感知 / 相对色度 / 饱和度三种意图，否则返回黑点 0；
- **v4 + 感知/饱和度**：直接返回固定的感知黑点常量
  `cmsPERCEPTUAL_BLACK = (0.00336, 0.0034731, 0.00287)`（`lcms2.h:299-301`）；matrix-shaper profile 例外，退化为 `BlackPointAsDarkerColorant()`；
- **v2 / 相对色度**：`BlackPointAsDarkerColorant()`（`cmssamp.c:64`）——取各色空间的最暗色剂组合（如 CMYK=100,100,100,100），经输入方向变换到 Lab，强制 a=b=0 去彩，L 裁剪到 [0, 50]，再转回 XYZ；
- 编译开关 `CMS_USE_PROFILE_BLACK_POINT_TAG` 打开时，相对色度意图可信任 media black point tag（去彩并裁剪 L ≤ 50，`cmssamp.c:283-311`），默认关闭因为"大量 profile 的该 tag 是坏的"（`cmssamp.c:235-240` 注释）。

### 5.2 目标侧：`cmsDetectDestinationBlackPoint()`（`cmssamp.c:402`）

采用 Adobe 公开论文的算法，专门回答"这个输出设备**实际能印出**多黑"：

1. 构造 Lab→设备→Lab 的**往返变换**（`CreateRoundtripXForm()`，`cmssamp.c:41`，内部是 4-profile 链 Lab→Profile→Profile→Lab，且 `BPC` 全关，避免递归）；
2. 对 L 轴采 256 点斜坡，强制单调（`cmssamp.c:509-511`）；
3. **相对色度**：若中段近似直线（`NearlyStraightMidrange`），直接以源黑点为结果；否则进入曲线拟合；
4. **曲线拟合**：取暗部归一化区间（相对色度 0.1–0.5，感知/饱和度 0.03–0.25），做最小二乘二次拟合，**顶点即目标黑点 L\***（`RootOfLeastSquaresFitQuadraticCurve()`，`cmssamp.c:334`）；
5. 特例：CMYK 类输出 profile + 相对色度 → `BlackPointUsingPerceptualBlack()`（`cmssamp.c:154`），用感知意图往返来**扣除 profile 内嵌的油墨总量限制（TAC）**。

**不对称的含义**：源侧回答"图像里最黑是什么"，目标侧回答"设备能重现的最黑是什么"，补偿矩阵正是把前者拉伸到后者。

---

## 6. 意图组合追踪：输入 / 打样 / 输出

### 6.1 普通多 profile 变换

`cmsCreateTransformTHR()`（`cmsxform.c:1301-1317`）对 N 个 profile 统一填充：

```c
Intents[i] = 用户指定的单一意图;
BPC[i]     = (dwFlags & cmsFLAGS_BLACKPOINTCOMPENSATION) ? TRUE : FALSE;
```

再经 `_cmsLinkProfiles()` 清洗（§4.4）。因此默认情形下**每个输出方向边界都施加逐段成对补偿**。

### 6.2 打样变换（proofing）

`cmsCreateProofingTransformTHR()`（`cmsxform.c:1372-1399`）构造 4-profile 链：

```c
hArray[4]  = { InputProfile, ProofingProfile, ProofingProfile, OutputProfile };
Intents[4] = { nIntent,      nIntent,         INTENT_RELATIVE_COLORIMETRIC, ProofingIntent };
BPC[4]     = { DoBPC,        DoBPC,           0,                            0 };
```

链路语义：`输入设备 → PCS → [打样profile 输出LUT] → 被打样设备值 → [打样profile 输入LUT] → PCS → [输出profile 输出LUT] → 最终设备`。中间经过被打样设备空间的一次往返，把颜色"裁剪"到被打样设备的色域/黑场，再由最终设备复现。

逐段追踪（结合 §4.1 的方向判定）：

| 段 | 边界 | 方向 | BPC 标志 | 实际是否补偿 |
|---|---|---|---|---|
| 0 | —（链首，输入方向） | 输入 | `BPC[0]=DoBPC` | **否**（首 profile 恒为输入方向，标志被忽略） |
| 1 | 输入 PCS → 打样 profile（输出方向） | 输出 | `BPC[1]=DoBPC` | **是**：输入黑点 → 打样设备目标黑点 |
| 2 | 打样 profile（输入方向） | 输入 | `BPC[2]=0` | 否（输入方向本就不计算） |
| 3 | 打样 PCS → 输出 profile（输出方向） | 输出 | `BPC[3]=0` | **否**（刻意关闭） |

**结论**：打样链路中 BPC 只落在**第 1 段（输入 → 打样）**。第 3 段不补偿是有意为之——这样被打样设备的黑点（经往返后的暗阶形态）以相对色度方式原样保留到最终输出，最终设备上呈现的是"模拟被打样设备黑场"的硬打样效果；若此处再补偿，会把暗阶拉伸到最终设备的黑点，破坏模拟意义。

### 6.3 黑保留意图（K-preserving intents）

`INTENT_PRESERVE_K_*` 系列经 `TranslateNonICCIntents()`（`cmscnvrt.c:673`）映射回 ICC 意图后走 `BlackPreservingKOnlyIntents()` / K-plane 专用链接器（`cmscnvrt.c:732` 起），其内部仍调用 `DefaultICCintents()` 生成主变换，BPC 语义与 §6.1 相同；K 通道的单独处理（`_cmsBuildKToneCurve`）叠加在其上。

---

## 7. 同一暗阶跨多个 PCS 边界时：补偿应落在哪一段

### 7.1 源码给出的答案

对链 `P0 → P1 → … → Pn-1`（n ≥ 2），设 `P1..Pn-1` 均为输出方向：

- 补偿**落在每一段"进入输出方向 profile 的 PCS 边界"上**，即段 `S_i = (P_{i-1} 的 PCS 出口, P_i 的 PCS 入口)`，前提是 `BPC[i]` 为真且两侧黑点不同；
- 每段独立成对计算：`S_i` 把 `P_{i-1}` 的源黑点拉伸到 `P_i` 的目标黑点；
- 同一暗阶依次经过 `S_1, S_2, …, S_{n-1}` 时被**逐段重缩放**，总效应是各段矩阵的复合（望远镜式接力）：输入黑点 → 中间 profile 黑点 → … → **最终输出 profile 的目标黑点**。

### 7.2 参考输出（reference output）

- **每一段的参考**是该段目的侧 profile 的目标黑点：`cmsDetectDestinationBlackPoint(hProfiles[i], Intent)`（`cmscnvrt.c:392`）；
- **整条链的最终参考输出**是最后一个输出 profile 经 Adobe 往返算法测得的目标黑点（v4 感知/饱和度时则为固定感知黑点常量）；
- 白点始终锚定 D50（矩阵约束 `[m]·D50 + off = D50`），暗阶围绕白点做线性拉伸。

### 7.3 界定：多配置文件链接时 BPC 应落在哪段

由源码行为可界定三条规则：

1. **落段规则**：BPC 落在且仅落在"输出方向 profile 的入口边界段"。输入方向段、devicelink 段、绝对色度段永远不落补偿。
2. **粒度规则**：补偿以**段**为粒度、由 `BPC[i]` 逐段开关；lcms 默认（单一 `cmsFLAGS_BLACKPOINTCOMPENSATION`）对所有输出方向段开启，形成逐段接力而非单点补偿。若应用层需要"只在最终输出设备补偿一次"的语义，必须自行构造 `BPC[]` 数组（用 `cmsCreateExtendedTransform()`），只把最后一个输出 profile 对应的位置置真。
3. **打样规则**：打样链路中补偿只能落在**输入 → 打样**段；**打样 → 输出**段必须关闭（lcms 已在 `cmsCreateProofingTransformTHR()` 中硬编码 `BPC[3]=0`），否则暗阶会被二次拉伸、打样模拟失效。

---

## 8. 关键源码索引

```
src/cmscnvrt.c
  169  ComputeBlackPointCompensation()   BPC 矩阵：a=(BPout−D50)/(BPin−D50), b=−D50(BPout−BPin)/(BPin−D50)
  329  IsEmptyLayer()                    恒等层判定（阈值 0.002）
  353  ComputeConversion()               绝对色度走白点缩放；其余意图在 BPC[i] 为真时计算黑点补偿
  391  cmsDetectBlackPoint(hProfiles[i-1])        源侧黑点
  392  cmsDetectDestinationBlackPoint(hProfiles[i]) 目标侧黑点（参考输出）
  421  AddConversion()                   矩阵锚定 XYZ，按 Lab/XYZ 边界包裹转换级
  511  DefaultICCintents()               链接主循环；609 行是唯一 BPC 计算/插入点
  1123 _cmsLinkProfiles()                BPC 清洗：绝对色度强制关；v4 感知/饱和度强制开
src/cmssamp.c
   41  CreateRoundtripXForm()            Lab→设备→Lab 往返（BPC 全关）
   64  BlackPointAsDarkerColorant()      最暗色剂法（v2/相对色度源侧）
  154  BlackPointUsingPerceptualBlack()  CMYK 输出扣除油墨限制
  241  cmsDetectBlackPoint()             源侧黑点检测入口
  402  cmsDetectDestinationBlackPoint()  目标侧黑点检测（Adobe 算法 + 二次拟合）
src/cmsxform.c
  1121 cmsCreateExtendedTransform()      N-profile 链接入口（BPC[] 逐 profile 传入）
  1301 cmsCreateTransformTHR()           单一意图/单一 BPC 标志展开为数组
  1372 cmsCreateProofingTransformTHR()   打样 4-profile 链：BPC={DoBPC,DoBPC,0,0}
include/lcms2.h
  299  cmsPERCEPTUAL_BLACK_X/Y/Z        v4 感知/饱和度固定黑点 (0.00336, 0.0034731, 0.00287)
src/lcms2_internal.h
   71  MAX_ENCODEABLE_XYZ               PCS 编码归一化系数
```
