# B6 test-app 判定表（A13 热键 / A10 自启 / KI-039 菜单冻结 / 命名与网格）
OK   A13 解析 Ctrl+Alt+Space  ok=1 mods=16387 vk=32
OK   A13 解析值 Ctrl+Alt+Space  
OK   A13 规范化往返 Ctrl+Alt+Space  Ctrl+Alt+SPACE
OK   A13 解析 ctrl+shift+f5  ok=1 mods=16390 vk=116
OK   A13 解析值 ctrl+shift+f5  
OK   A13 规范化往返 ctrl+shift+f5  Ctrl+Shift+F5
OK   A13 解析 Win+Alt+K  ok=1 mods=16393 vk=75
OK   A13 解析值 Win+Alt+K  
OK   A13 规范化往返 Win+Alt+K  Alt+Win+K
OK   A13 解析 Ctrl+Alt+9  ok=1 mods=16387 vk=57
OK   A13 解析值 Ctrl+Alt+9  
OK   A13 规范化往返 Ctrl+Alt+9  Ctrl+Alt+9
OK   A13 解析 Space  ok=0 mods=0 vk=0
OK   A13 解析 Ctrl+  ok=0 mods=2 vk=0
OK   A13 解析 Ctrl+Alt+Nope  ok=0 mods=3 vk=0
OK   A13 解析   ok=0 mods=0 vk=0
OK   A13 默认键位可解析  
OK   A13 首次注册热键成功（Ctrl+Alt+Shift+F13）  
OK   A13 同键二次注册失败 = 冲突可判定  
OK   A10 自启写入成功  
OK   A10 写后查询为启用  "C:\Users\19155\Desktop\MacFolder\build\bin\MacFolder.exe"
OK   A10 命令是带引号的 exe 全路径  "C:\Users\19155\Desktop\MacFolder\build\bin\MacFolder.exe"
OK   A10 关闭成功  
OK   A10 关闭后查询为未启用  
OK   A10 门禁未触碰真实自启项  
OK   KI-039 托盘项数 = 6  n=6
OK   KI-039 托盘项序[0]  显示全部
OK   KI-039 托盘项序[1]  隐藏全部
OK   KI-039 托盘项序[2]  新建文件夹
OK   KI-039 托盘项序[3]  设置
OK   KI-039 托盘项序[4]  关于
OK   KI-039 托盘项序[5]  退出
OK   KI-039 面板项数 = 7  n=7
OK   KI-039 面板项序[0]  展开/收起
OK   KI-039 面板项序[1]  新建程序文件夹
OK   KI-039 面板项序[2]  重命名
OK   KI-039 面板项序[3]  排序方式
OK   KI-039 面板项序[4]  打开数据文件夹
OK   KI-039 面板项序[5]  设置
OK   KI-039 面板项序[6]  退出
OK   A15 条目菜单仍为 6 项  
OK   B6 空配置 id = g-01  g-01
OK   B6 空配置名 = 程序文件夹  程序文件夹
OK   B6 已有 1 个 → 下一个 id = g-02  g-02
OK   B6 已有 1 个 → 下一个名字含数字 2  新建文件夹2
OK   B6 按最大编号 +1（不按个数）  g-08
OK   B6 非 g-NN 的 id 不干扰编号  g-01
OK   D2 3x3  
OK   D2 4x4  
OK   D2 5x4  
OK   D2 非法容量回落 fallback  3x3
OK   KI-202 夹具落盘（两个文件夹各有 2 项）  
OK   KI-202 两个文件夹各建一条窗口  
OK   KI-202 面板菜单「按名称排序」可执行并落盘  
OK   KI-202 落盘后可重新载入  
OK   KI-202 排序只改 w0 的条目（a,c）  a,c
OK   KI-202 **另一个文件夹一点没动**（x,y）  x,y

# 汇总: checks=57 fail=0
