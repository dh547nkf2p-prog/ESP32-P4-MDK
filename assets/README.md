# assets

原始设计资源（PNG、TTF、UI 工程文件）放这里，由 `tools/assets_gen.py` 转换成固件可用格式。

规则：

- 原始文件入库；转换产物在构建时生成到 `build/`，避免大二进制文件污染 diff。
- 超过数百 KB 的资源走独立数据分区（见 `partitions.csv` 的 `storage`），不要塞进 app 镜像。
