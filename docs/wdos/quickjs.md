# QuickJS 运行时

`build.py` 在存在 `.repos/quickjs` 时把 QuickJS 独立解释器 `qjs` 编译为 `/qjs.img`, 并把
`Examples/wdos/quickjs/qjs_test.js` 与 `Examples/wdos/examples/hello.js` 打包为 `/qjs_test.js` 与 `/examples/hello.js`.

```text
wdos:/> run /qjs.img -e "print(1 + 2)"
wdos:/> run /qjs.img /examples/hello.js
wdos:/> run /qjs.img /qjs_test.js
```

## 能力

- 完整 QuickJS 解释器, 支持脚本文件与 `-e` 表达式求值;
- ES 标准内建对象、模块加载基础流程与 `--std` (`std`/`os` 模块基础接口).

## 限制

- wdos 单任务环境没有进程/线程/动态库: `quickjs-libc` 的 `os.exec`/`os.fork`/`os.waitpid`、`Worker`、`dlopen`
  不可用 (兼容层返回错误), `Atomics.*` 在编译期禁用;
- `os` 模块的文件与目录操作通过 wdos picolibc POSIX 层转发到 wdos syscall (`chdir` 仍返回 `ENOSYS`);
- QuickJS 镜像约 10.8 MiB, 首次运行需要从 ext2 卷读取全部代码段, 比普通小镜像慢一些.
