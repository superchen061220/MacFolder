# B6b test-settings 判定表（A24：三组结构 / 逐字段往返 / 定位 clamp / 三入口）
OK   B6b 设置窗口创建  
OK   D74 设置窗可被截图（WDA_NONE）  aff=0
OK   A24 分组 = 3 组（外观/行为/数据）  
OK   A24 行数 = 12（导出/导入按 F12 不渲染；G4 恢复模糊 + 新增不透明度/白纱）  n=12
OK   A24 行文案[0]  主题
OK   A24 行文案[1]  折射强度
OK   A24 行文案[2]  背景模糊
OK   A24 行文案[3]  玻璃不透明度
OK   A24 行文案[4]  白纱
OK   A24 行文案[5]  默认网格容量
OK   A24 行文案[6]  启动后收起
OK   A24 行文案[7]  全局热键
OK   A24 行文案[8]  开机自启
OK   A24 行文案[9]  同类工具共存提示
OK   A24 行文案[10]  数据目录
OK   A24 行文案[11]  便携模式
OK   KI-084 两处「写而不读」被标注（coexist/portable）  
OK   KI-084 提示文案含「写而不读」  
OK   B7b-1 主题行不再标「写而不读」  浅色 / 深色 / 跟随系统
OK   B7b-1 主题行写明三档（浅色/深色/跟随系统）  浅色 / 深色 / 跟随系统
OK   UI-5 宽 = 396 DIP（96dpi ⇒ 396px）  396
OK   A24 窗口高 = 三组十行的实际累计（>400px）  600
OK   A24 十行自上而下不重叠且都在窗口内  
OK   B6b 面板 PNG 导出（96dpi）  docs/evidence/UI-fix-20261210/settings\B6b-settings-96dpi.png
OK   B6b PNG 非空（>10KB）  size=53830
OK   B6b 圆角外侧透明（(0,0) alpha ≈ 0）  alpha=0
OK   B6b 150% DPI 宽度等比（594px）  594
OK   B6b 面板 PNG 导出（144dpi）  
OK   P2-B 144dpi 重建后右侧格式仍带省略号  
OK   P2-B 回到 96dpi 后右侧格式仍带省略号  
OK   A24 主题 → light  light
OK   A24 主题 → auto  
OK   A24 主题 → dark  
OK   A24 网格 → 4x4  4x4
OK   A24 网格 → 5x4  
OK   A24 启动后收起 → on  
OK   A24 自启 → on（仅内存；注册表由 main 的副作用负责）  
OK   A24 共存提示 → off  
OK   A24 便携模式 → on  
OK   A24 热键 → Ctrl+Shift+F5  Ctrl+Shift+F5
OK   A24 非法热键被拒绝且不改值  
OK   A24 同值不重复落盘  
OK   A24 数据目录「打开目录」可点击  
OK   A24 滑块 0 → 0.0  
OK   A24 滑块 37 → 0.37  0.370000
OK   A24 滑块 100 → 1.0  
OK   A24 越界收窄到 100 → 1.0  
OK   A24 越界收窄到 0 → 0.0  
OK   A24 读回 50  50
OK   G4 不透明度 0 → 0.0  
OK   G4 不透明度 68 → 0.68  
OK   G4 不透明度读回 68  
OK   G4 不透明度 100 → 1.0  
OK   G4 白纱 50 → 0.5  
OK   G4 白纱读回 50  
OK   G4 白纱 0 → 0.0（无白雾）  
OK   G4 背景模糊 37 → 0.37  
OK   A24 命中区前置：标签区点击确实落在该行内  
OK   A24 点滑块行标签区不改值（命中区 == 绘制区）  before=0.500000 after=0.500000
OK   B-2 前置：四个 Toggle 行的标签区点击都确实落在行内  
OK   B-2 点 Toggle 行标签区不改值、不落盘（命中区 == 绘制区）  
OK   B-2 反向：点开关本体仍能翻转（不是把功能关掉换来的绿）  before=1 after=0
OK   C-1 「启动后收起」有提示文案（非空）  启动后自动收起为桌面块，不留在屏幕上
OK   A24 拖动中不落盘（逐帧只预览）  begin=0 move=0
OK   A24 松手时落盘一次，且最终值生效  callback=1 value=0.230000
OK   A24 重新载入成功  
OK   A24 十字段重启保持  theme=dark grid=5x4 hotkey=Ctrl+Shift+F5 glass=0.500000
OK   A18 空间充足 → 在挂件右侧（+56）  (952,304)
OK   A18 右侧不够 → 翻转到左侧  (1348,304)
OK   A18 两侧都不够 → 四边 clamp 后完整可见  (84,104)
OK   A18 四角 + 中央锚点全部不越界  
OK   A24 入口①：托盘 6 项含「设置」  
OK   A24 入口②：面板 7 项含「设置」  
OK   A24 入口③前置：挂件窗口创建  
OK   A24 入口②：面板「设置」真的派发到钩子  id=-2
OK   A24 入口②：未接受的 id 不会冒充「设置」  id=-2
OK   A24 入口③：收起态图标右键 → 面板菜单（与面板同源）  
OK   A24 窗口外右键 → 无菜单  
OK   A24 展开态存在可命中的条目格（前置）  animating=0 frames=50 rect=275x275
OK   A24 展开态：格上右键 → 条目菜单  
OK   A24 Esc 关闭面板  

# 汇总: checks=81 fail=0
