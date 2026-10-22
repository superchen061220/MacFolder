# B7a-1 test-capture 判定表（服务常驻 / 自反馈 / ACCESS_LOST / 跨屏 / 预算）
     环境探测（无标记窗，1.5s）：来帧=14 ⇒ 桌面在持续变化（动态壁纸/合成）
OK   环境段：出帧被限到 ≤30fps（隐私上限）  frames=14
OK   退订后 duplication 立即释放（隐私：无订阅者不抓）  outputs=0
OK   夹具：标记窗 A + 驱动窗 B 创建
OK   S1 96×96 成本可测
     96×96: copy p50=0.00 p95=0.00 / map p50=0.13 p95=0.18 / 合计 p95=0.18 ms
OK   S1 580×492 成本可测
     580×492: copy p50=0.00 p95=0.00 / map p50=0.17 p95=0.38 / 合计 p95=0.38 ms
OK   S1 580×492 拷贝+回读 p95 ≤ 8ms（60fps 预算的一半）  0.38 ms
     对照 B1：取帧+拷贝+回读 64×64 = 17.1ms（含等待）；本口径把三段拆开
OK   跨屏：跨两块屏拆成 2 段且偏移正确  n=2
OK   跨屏：完全在副屏 → 1 段且 output=1
OK   跨屏：完全在桌面外 → 0 段
OK   跨屏：负坐标副屏 + 跨屏 → 2 段且第一段 dst 从 0 开始  n=2
OK   跨屏：重叠布局不丢段（按 output 顺序各出一段）  n=2
OK   跨屏：空区域 → 0 段
OK   服务 Start
OK   订阅成功（并集区域）
     静止段前光标=(1559,1036) 是否在订阅内=否
OK   静止段：1.5s 出帧 ≤ 45（30fps 上限 + 余量）  delta=42
SKIP 静止零帧：本机动态壁纸使桌面不成段静止 ⇒ 该项不可判定（改判限频上限 + 退订释放）
OK   桌面变化 → 1.2s 内出帧  delta=5
OK   帧内容 = 驱动窗绿色  rgb=(0,255,0)
OK   自反馈 A 组（未排除）能拍到品红  n=9216
OK   SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE) 成功
OK   自反馈 B 组（已排除）品红 = 0  n=0
OK   分层窗未排除时能拍到品红  n=9216
OK   分层窗设 WDA 后品红 = 0（WDA 支持分层窗）  aff=1 n=0
SKIP 子窗口夹具：分层子窗口在普通宿主下不可见（n=0）⇒ 不能用它判定自反馈
OK   WDA 对子窗口返回失败（API 只支持顶层窗口）  aff=0
OK   Suspend 后变化不再出帧  delta=0
OK   Resume 后恢复出帧  delta=5
OK   强制丢弃 duplication → 重建计数 +1  before=1 after=2
OK   重建后仍能出帧  delta=5
OK   长时：3s 出帧 ≤ 90（30fps 上限 + 余量）  frames=85
OK   长时：变化 3s 来帧 ≥3  frames=85
     统计：delivered=296 acquired=302 timeouts=0 skipped=3 rebuilds=2
     平均：acquire=0.22ms copy=0.00ms map=0.82ms max=11.84ms
OK   服务空闲（无订阅）2s CPU ≤ 0.5%（A4 预算）  0.00%

# 汇总: checks=30 fail=0
