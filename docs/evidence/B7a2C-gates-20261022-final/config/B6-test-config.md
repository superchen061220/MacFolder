# B6 test-config 判定表（KI-032 迁移 / KI-038 settings 全字段 / 原子写）
OK   S1 夹具写盘  
OK   S1 Load 成功  
OK   S1 settings 全字段缺省值  theme=auto glass=0.500 grid=3x3 collapse=0 hotkey=Ctrl+Alt+Space coexist=1 portable=0 onboard=0 autostart=0
OK   S1 folders 数量  n=1
OK   S2 原子写成功  
OK   S2 重新载入成功  
OK   S2 settings 全字段往返  theme=dark glass=0.250 grid=5x4 collapse=1 hotkey=Ctrl+Shift+F5 coexist=0 portable=1 onboard=1 autostart=0
OK   S2 多文件夹数量  n=2
OK   S2 每文件夹 positions 不串  
OK   S2 items 跟随各自的文件夹  
OK   S2 写出的文件是 schema 2 + settings + folders  
OK   S3 夹具写盘  
OK   S3 非法值不导致载入失败  
OK   S3 非法 theme 回落 auto  auto
OK   S3 glassStrength 越界回落 0.5  
OK   D60 旧配置里的 settings.expand 被忽略（并记日志）  
OK   S3 非法 grid 回落 3x3  
OK   S3 非法 hotkey 回落默认  Ctrl+Alt+Space
OK   S3 类型错误 collapseAfterLaunch 回落 false  
OK   S3 类型错误 coexistWarn 回落 true  
OK   S3 原值进了日志（不是静默丢弃）  B6ILLEGAL20768
OK   S4 夹具写 v1 配置  
OK   S4 v1 载入成功  
OK   S4 标记为已迁移  
OK   S4 迁移后 schema=2  
OK   S4 monitor/x/y → positions 映射  
OK   S4 lastMonitor 取旧 monitor  
OK   S4 首个文件夹的 appearance.theme → settings.theme  dark
OK   S4 appearance.grid 保留为每文件夹覆盖  
OK   D60 迁移时 appearance.expand 被忽略（记日志）  
OK   S4 items 不丢  
OK   S4 迁移前备份 .bak-v1 且逐字节一致  C:\Users\19155\AppData\Local\Temp\mf-b6-config-20768-70455484\v1.json.bak-v1
OK   S4 迁移后写回  
OK   S4 写回后可读  
OK   S4 磁盘上已是 schema 2 + folders[]（且 monitor/expand 已消失）  
OK   S5a 高 schema 拒绝载入  配置 schema=99 高于本程序支持的 2
OK   S5a 拒绝时不动原文件  
OK   S5b 缺字段仍可载入  
OK   S5b 补出默认文件夹  
OK   S5b settings 用默认值  
OK   S5c 空 folders 仍可载入  
OK   S5c 补出默认文件夹  
OK   S5c 已写 settings 不被覆盖  5x4
OK   S6 第二次写留下 .bak  C:\Users\19155\AppData\Local\Temp\mf-b6-config-20768-70455484\bak.json.bak
OK   S6 .bak 是上一版本（grid 3x3）  
OK   S6 当前文件是新版本（grid 4x4）  
OK   S6 不残留 .tmp  

# 汇总: checks=47 fail=0
