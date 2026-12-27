# 构建清单与布局配置

wdos 的构建由 JSON 清单 `Examples/wdos/build_manifest.json` 驱动, 数据决定构建哪些子模块、每个子模块需要哪些文件,
以及编译产物在 wdos 镜像中的存放目录与后缀名. `Examples/wdos/build.py` 只是薄入口, 实现拆分为 `Examples/wdos/wdos_build/`:

| 文件/目录                | 职责                                                                                    |
|--------------------------|-----------------------------------------------------------------------------------------|
| `build_manifest.json`    | 子模块声明、必需文件、编译选项和默认安装布局                                            |
| `wdos_build/manifest.py` | 加载/合并 JSON 配置、筛选子模块、校验必需文件、解析布局                                 |
| `wdos_build/builder.py`  | 编译/汇编/链接、picolibc 构建、镜像打包等通用服务                                       |
| `wdos_build/submodules/` | 各 `kind` 的处理器 (`kernel`, `programs`, `m2`, `picolibc`, `guest_tool`, `staging` 等) |

## 子模块清单

`submodules` 是数组, 每项至少包含 `id` 与 `kind`:

- `id`: 唯一模块名, 也是覆盖 `enabled_submodules`/`disabled_submodules` 时使用的名字;
- `kind`: 处理器类型, 例如 `kernel`、`firmware`、`programs`、`m2`、`picolibc`、`picolibc_tool`、`stage_tree`、`stage_glob`;
- `required`: 该子模块必须存在的文件列表 (相对仓库根目录);
- `sources`/`c_sources`/`asm_sources`/`host_sources` 等: 实际编译或链接的输入文件, 同样在构建前校验存在;
- `group`: 可选, 例如 `toolchain`; `--skip-toolchain` 会跳过整个 `toolchain` 组, 且该组缺少
  `.repos/M2-Planet` 或 `.repos/picolibc` 时自动跳过;
- `optional`: 可选子模块在 `requires_paths` 缺失时自动跳过 (例如缺少 `.repos/lua` 时的 `lua` 模块);
- `kind` 专用字段: 例如 `m2` 的 `host_sources`/`guest_sources`, `picolibc` 的 `meson_options`/`platform_sources`,
  `picolibc_tool` 的 `sources`/`common_flags`/`output_stem`, `stage_*` 的 `source`/`target`/`patterns`.

修改 `submodules` 即可增删模块、调整编译文件列表或顺序; 缺少必需文件时构建会在编译前报出具体模块和路径.

## 覆盖配置 (`--config`)

`build.py --config <json>` 接受一个 JSON 覆盖文件, 也可以直接编辑 `build_manifest.json`.
覆盖文件支持:

- `layout`: 与默认布局深度合并;
- `enabled_submodules`: 只构建列出的子模块 (按清单顺序);
- `disabled_submodules`: 禁用列出的子模块;
- `submodules`: 整体替换默认子模块列表;
- `groups` / `compile_c`: 与默认值深度合并.

只改布局时, 配置可以很短, 例如:

```json
{
  "layout": {
    "programs": {
      "*": {"path": "/bin"},
      "hello": {"suffix": ".wd"},
      "status": {"path": "/tools", "suffix": ""}
    },
    "artifacts": {
      "lua": {"path": "/lang", "suffix": ".bin"},
      "wdos_picolibc": {"suffix": "o"}
    }
  }
}
```

## 编译产物布局

`layout` 有三个层级, 优先级从高到低:

1. `layout.programs.<程序名>` 或 `layout.artifacts.<产物 id>`;
2. 同命名空间下的通配项 `"*"`;
3. `layout.default`;
4. 产物内置默认值.

每个条目支持以下字段:

- `path`: wdos ext2 镜像内的目录, 例如 `/`、`/bin`、`/lang/lua`; 缺少前导 `/` 会自动补齐, 支持多级目录;
- `suffix`: 文件名后缀, 例如 `.img`、`.bin`、`.wd`; 缺少前导 `.` 会自动补齐;
- `strip_suffix`: 可选布尔值; 为 `true` 时去掉文件名后缀 (例如 `lua.img` 生成 `lua`), 优先于 `suffix`.

`path`/`suffix` 字段为空字符串或未配置时向下回退到默认值. 因此 `"suffix": ""` 会使用内置默认后缀
(镜像 `.img`、对象 `.rwo`、静态库 `.a`), 不会生成无后缀文件; 需要无后缀时请使用 `"strip_suffix": true`.
若指定 `path` 与 `suffix`, 最终镜像路径为 `<path>/<stem><suffix>`.

静态安装文件可通过 `layout.files` 按原始镜像路径重定位 (键为导入时的绝对路径), 例如:

```json
{
  "layout": {
    "files": {
      "/app.ld": {"path": "/script"},
      "/m2.ld": {"path": "/script", "suffix": ".ld"}
    }
  }
}
```

`layout.files` 同样支持 `"*"` 与 `layout.default` 回退; 未匹配的静态文件保持原路径.

内置默认布局 (不配置时与原构建完全一致):

| 布局键            | 产物 id                                                                       | 默认位置    | 默认后缀 |
|-------------------|-------------------------------------------------------------------------------|-------------|----------|
| `programs.<name>` | `hello`, `status`, `fault` 等 `programs/*.c`                                  | `/`         | `.img`   |
| `artifacts.<id>`  | `m2`, `windasm`, `windld`, `pico_hello`, `qbe`, `cproc`, `lua`, `qjs`, `tree` | `/`         | `.img`   |
| `artifacts.<id>`  | `libc-core`, `m2_crt0`                                                        | `/`         | `.rwo`   |
| `artifacts.<id>`  | `wdos_picolibc`, `wdos_socket`, `wdos_multi3`, `wdos_start`                   | `/picolibc` | `.rwo`   |
| `artifacts.<id>`  | `libc`, `libos-fallback`                                                      | `/picolibc` | `.a`     |

说明:

- 子模块 `id` 用于选择构建 (如 `quickjs`), 编译产物 `id` 用于布局 (如 `qjs` 对应 `/qjs.img`);
  清单中的 `artifact` 字段可显式指定产物 id;
- `wdos.img`、`bootloader.img`、`keyboard_firmware.img` 是 host 侧启动输入, 不进入 ext2 卷, 名称固定;
- 独立程序/解释器镜像的 host 输出文件名会跟随解析后的后缀 (例如 `hello.wd`、`lua.bin`);
  `.rwo`/`.a` 中间产物仍使用原文件名链接, 只有写入镜像时的路径与后缀变化;
- `m2libc/`、`picolibc/include/`、`examples/` 等未编译的静态文件默认保持子模块清单配置的目标目录, 可用 `layout.files` 按原始镜像路径覆盖;
- 更改 `.rwo`/`.a` 或链接脚本的镜像内路径/后缀后, 镜像内编译命令不会自动改写, 使用 guest 工具链时需保持路径一致.
