# 指令设计

## I. 基础指令与标量 ALU

---

- [指令设计](#指令设计)
  - [I. 基础指令与标量 ALU](#i-基础指令与标量-alu)
    - [1.1 寄存器定义](#11-寄存器定义)
    - [1.2 内存与寄存器访问(L/S)](#12-内存与寄存器访问ls)
    - [1.3 标量ALU](#13-标量alu)
    - [1.4 跳转族](#14-跳转族)
    - [1.5 设备命令](#15-设备命令)
    - [1.6 统计](#16-统计)
  - [II. 杂项](#ii-杂项)
    - [2.1 伪指令, 注释, 与计算](#21-伪指令-注释-与计算)
    - [2.2 书写](#22-书写)
      - [2.2.1 描述](#221-描述)
      - [2.2.2 示例](#222-示例)
      - [2.2.3 立即数指示位](#223-立即数指示位)
    - [2.3 碎碎念(Q and A)](#23-碎碎念q-and-a)
    - [2.4 其它说明](#24-其它说明)
    - [2.5 配置信息](#25-配置信息)
    - [2.6 镜像格式](#26-镜像格式)
    - [2.7 MMIO 与设备](#27-mmio-与设备)
    - [2.8 MMU 与内存权限](#28-mmu-与内存权限)
    - [2.9 BootLoader 流程](#29-bootloader-流程)
    - [2.10 系统控制、特权、异常与中断](#210-系统控制特权异常与中断)

---

### 1.1 寄存器定义

从功能上看, 实际上只有 12 个寄存器才是真正常用的:

01 - AX  - Accumulator
02 - BX  - Base
03 - CX  - Count
04 - DX  - DATA
05 - SI  - Source Index
06 - DI  - Destination Index

07 - STP - Stack Top Pointer
08 - SBP - Stack Bottom Pointer
09 - LR  - Link  Register
10 - PC  - Program Pointer
11 - FP  - Frame Pointer
12 - MX  - Misc

而现在大家都把其中部分寄存器当成通用寄存器使用, 所以 1~6 完全可以退化成通用寄存器
那么我们就只剩下了 [STP, SBP, LR, PC, FP, MX] 这六个, 然后再加 6 个通用寄存器
按照一些传统, 直接提升到 2^4=16 个寄存器即可, 6 具名, 10 通用

具名寄存器与通用寄存器编号如下

00    - MR  - Misc  Register
01~0A - NR1 ~ NRA - Normal Register 1 ~ A (通用寄存器)
0B    - TPR - (Stack) Top Pointer Register     栈顶指针
0C    - BPR - (Stack) Bottom Pointer Register  "整个栈"的底
0D    - LR  - Link  Register
0E    - NIP - Next Instruction Pointer (PC)
0F    - FPR - Frame Pointer Register  "当前"帧底

通用寄存器使用 "NR{HexIndex}" 作为名称,
例如第四号通用寄存器就是 "NR4", 释义为 "Normal Register 4"
而第十号通用寄存器则是 "NRA", A 也就是十六进制的十

> 需要说明的是, 虽然我已经在极力避免任何隐式修改了, 但是 JMP+LR 却是我无能为力的
> 
> —— 我们总是需要一个无论是谁都能认可的寄存器去存放返回地址, 而不是大家都自定义, 那样各种外部库之间就乱套了!

---

### 1.2 内存与寄存器访问(L/S)

用于砍掉特殊括号语法, 变量在非对应指令下都直接取内容, 而不是传统的直接操作地址

LOAD  访存, "LOAD var rd": 将 var 对应内存中的值(64-bit)装载进寄存器 rd, 只能用于搬内容<br><br>
ALOAD "Address Load", 访存, "ALOAD var rd":<br>
      将 var 的值视为地址, 解引用取出此地址中存储的值(64-bit), 装载进寄存器 rd<br>

STR   访存, "STR reg var": 将寄存器 reg 的值(64-bit)直接存入变量 var 的内存<br><br>
STRAI 访存, 将立即数的值存入给定内存,<br>
      例如 "STRAI 4, 65534 value",<br>
      它表示 immlen=4, 立即数位宽为 2^4=16-bit, 65534 在此位宽内, 然后存入value的内存里<br>
      immlen 表示位数指数: 立即数位宽 = 2^immlen 位<br>
      例如 immlen=2 对应 4-bit 位宽, 最大值为 0b1111<br>
      imm 字段为 36-bit: 低 32-bit 存放立即数值, 高 4-bit (bit35~32) 作为指示位<br>
      立即数值最多 32-bit, 因此 immlen 只允许 0~5 (对应 1/2/4/8/16/32-bit 位宽)<br>
      更长的立即数以后由汇编器生成多条指令拼装<br><br>
STRA  访存, "STRA reg var": reg 中存储的是一个地址, 以该地址读取内存内容,<br>
      并把读到的值(64-bit)存入 var, 属于间接读<br><br>
ASTR  访存, 将rd的值视为地址, 把s1的内容写入rd给出的地址<br>
      两个参数均为寄存器; "写入地址来自寄存器值"<br>
      "Address Store"<br>
      "ASTR NR1 NR2"<br>

> 很遗憾, 设计上确实很美好, 但是由于 INST 的设计问题,<br>
> 导致 STR/ASTR 和各种 LOAD 都变成了 s1/s2 可以接受任意寄存器/变量的情况<br>
> 它不再那么的简洁且正交了, 我很痛苦

从内存中读取时一次得到寄存器宽度(64-bit)的值, 写入时同样写入 64-bit

机器级访存约定 (var 简单形式):
汇编器负责把含寄存器运算的地址表达式(如 LET 展开后的 FPR-8)降级为额外的地址计算指令,
将有效地址存入某个临时寄存器 A; CPU 的访存指令只接受地址在寄存器中的形式.
字段分配如下(s2 目前不使用):
 - LOAD  var rd : s1=A, rd=dest        -> rd = mem[reg[A]]
 - ALOAD var rd : s1=A, rd=dest        -> rd = mem[mem[reg[A]]]
 - STR   reg var: s1=src, rd=A         -> mem[reg[A]] = reg[src]
 - STRA  reg var: s1=ptr, rd=A         -> mem[reg[A]] = mem[reg[ptr]]
 - STRAI imm var: rd=A, imm=value      -> mem[reg[A]] = imm
 - ASTR  s1 rd  : s1=src, rd=A         -> mem[reg[A]] = reg[src]

COPY  不可访存, 只用于寄存器间传递数据
      (其实就是传统汇编的MOVE, 功能是一致的, 只是语义更合理)

LOADI 砍掉,
      用于把立即数存入指定寄存器,
      可以用 STRAI + LOAD 模拟, 保持精简, 多一点内存访问也认了

---

### 1.3 标量ALU

我们不允许ALU操作直接对接内存, 内存操作只能由L/S指令发出
下方可能出现的"val"等均指寄存器

SADD "Special Add", 三参, "SADD reg1, reg2 result", 不隐式改标志位/寄存器
     两源一目标依次对应指令字段 s1, s2, rd
     是一种类似 RISC-V 的方案
SSUB "Special Sub", 三参, 类似SADD
     指令字段 s1, s2, rd 依次为第一操作数、第二操作数、结果接收者
     "SSUB 4, TPR TPR" 中的 4 编码在指令 immediate 字段中, 表示把 4 - TPR 的结果存入 TPR
     不支持 imm-imm (两个操作数同时为立即数)

NANDT "NAnd Something to receiver" -> "NAnd to",
     三参, "NANDT reg1, reg2 receiver",
     不改变全局标志位, 将结果存入指定位置, 全称为 NAnd a, b to result
XORT 砍掉, 可用NANDT模拟
CMPT 砍掉, 可用SUBM模拟

ARSFT 算数右移, 砍掉, 可以用逻辑位移模拟得到
LRSFT 逻辑右移
LSFT  左移, "LSFT 4, Value_or_Register Receiver"
      s1 为条件(移位量)字段, 允许寄存器或立即数, 立即数编码在 imm 字段
      s2 为被移位对象, 必须是寄存器; 结果写入 rd
      不允许对立即数本身做移位; 立即数作为被移位数并写回寄存器的情形
      需要汇编器做折叠, 不是 CPU 主动发起的

(循环模拟的SHIFT太慢了, 请允许我开一点挂吧)
(左移没有算数/逻辑的区分)


LGR "Left Greater than Right", 左是否大于右?
    为真时, result 赋值为 1
    "LGR val1, val2 result" -> result = val1 > val2 ? 1 : 0

---

### 1.4 跳转族

跳转目标可以是立即数或者寄存器
JZ/JNZ 的 s1 位置必须是寄存器, 不能是变量
target 也必须是寄存器/立即数, 不允许使用变量值作为地址进行跳转

JMP  标准无条件跳转, "JMP address"
JZ   两参(Jump-if-Zero variable target), 不依赖全局标志位, 当 s1 寄存器的值==0时跳转到target
JNZ  类似JZ, 当 s1 寄存器的值!=0时跳转到 target

---

### 1.5 设备命令

HALT "挂空挡怠速行驶"

TRAP 磁盘陷阱, 汇编格式:
     "TRAP DISK, sub_op, addr_reg, mem_reg status_reg"
     sub_op 为 SELECT_D / READ_D / WRITE_D
     addr_reg 寄存器存放块地址, mem_reg 寄存器存放客户机内存缓冲区地址
     status_reg 寄存器存放 8 字节完成状态写回地址
     READ_D / WRITE_D 当前一次处理一个块, CPU 投递到 SSD 任务队列后立即继续执行

TRAP SOFT "Software Trap", 无操作数的显式软件陷阱:
     "TRAP SOFT"
     触发同步异常向量 CPU_VECTOR_SOFTWARE_TRAP(5), EPC 指向该 TRAP SOFT 指令自身
     它是通用 CPU 软件陷阱, 不绑定任何操作系统的 syscall 约定;
     需要跳过 trap 的软件自行把 EPC 增加 8

TRAP WAIT "Wait For Interrupt", 无操作数的等待操作:
     "TRAP WAIT"
     若当前存在 INTC PENDING & ENABLE 中断则不等待, 否则 CPU 进入等待状态:
     停止取指执行, 不消耗指令步数, 模拟器主循环休眠并继续驱动外设
     任一 enabled pending interrupt 出现时唤醒 CPU, 从 TRAP WAIT 的下一条指令继续;
     若 STATUS.IE=1, 唤醒后在下一条指令边界按正常中断流程进入 handler;
     若 STATUS.IE=0, 直接继续执行下一条指令, 不进入 trap handler
     TRAP WAIT 本身不修改 CSR, 不产生同步异常, 保留位非零视为非法指令异常

---

### 1.6 统计

寄存器:
 1. 具名寄存器: [ TPR, BPR, LR, NIP, FPR, MR ]
 2. 通用寄存器: [ NR1, NR2, ..., NR9, NRA ]

助记符:
 1. 内存与寄存器: [ LOAD, ALOAD, STR, STRA, STRAI, COPY, ASTR ]       (7)
 2. ALU      : [ SADD, SSUB, NANDT, LSFT, LRSFT ]                     (5)
 3. 跳转族   : [ JMP, JZ, JNZ ]                                       (3)
 4. CPU 状态 : [ HALT, TRAP ]                                         (2)
 5. 系统/特权: [ CSR, ERET ]                                          (2)
 6. 比较     : [ LGR ]                                                (1)

共计:
 6 + 10 = 16 通用/具名寄存器
 7 + 5 + 3 + 2 + 2 + 1 = 20 助记符

---

## II. 杂项

### 2.1 伪指令, 注释, 与计算

行注释    // Comment
块注释    /* Comment */
符号绑定  LET Condition, source name    伪指令
(LET 等同其它汇编器中的 EQU, 只是预处理替换, CPU 不认识它)
(Condition 是由用户提供的寄存器, 汇编器在展开变量访问时用它做临时计算)
(必须提供 Condition, 汇编器不隐藏占用任何寄存器)
栈向低地址(向下)增长, 寄存器按 8 字节步长压栈
汇编器需要额外临时寄存器时, 将 NRA 压栈保存, 使用后弹栈恢复
(总之就是一点高级语言的习惯, let 用习惯了)
(为什么一定要什么 EQU 之类的东西)

伪指令与数据段语法见 Assembler/pseudo_inst.md

寄存器/变量使用符号数学, 得到的是内存地址计算
寄存器/变量使用汇编数学, 得到的是值计算

---

### 2.2 书写

#### 2.2.1 描述

此汇编的书写:

[Action] \[Group] \<Receiver>
 * 读作 "Action from(if) Group to Receiver"

此处各括号仅做位置标记, 实际书写时不应存在
中括号 [/]: 必须
尖括号 </>: 可选

Action   即为助记符
Receiver 可选的结果接收者

Group: 动作所需的参数与条件, 按照下图排序

[ Condition | Object 1 | Object 2 | Immediate ]

各块之间按照英文半角逗号来连接, 中间可以有可选空格
Group 和 Receiver 之间只能有空格, 不接受 Group 末尾逗号

这里的 Condition, 指的是 Action 所需要的额外参数,
    Object 是 Action 所读取的对象, 可以是寄存器/变量, 或者其它什么东西

---

#### 2.2.2 示例

举个例子, 对于逻辑左移, 它需要有一个被读取的源, 还需要一个值来告诉它位移多少位, 这里的offset就是条件

```WindAssembly
COPY BPR TPR

COPY TPR FPR

SSUB TPR, 8 TPR

LET NR1, FPR-8  original
LET NR2, FPR-16 offset

STRAI 2, 6 original
STRAI 2, 8 offset

// original = original << offset
LSFT offset, original original

COPY FPR TPR
```

#### 2.2.3 立即数指示位

imm 字段 36-bit 中: 低 32-bit 为立即数数值, 高 4-bit (bit35~32, imm tag) 为指示位.
不增加 kind/操作数格式; 由这 4-bit 指示立即数占哪个操作数位置, 或跳转寻址方式.

ALU 指令(SADD/SSUB/NANDT/LGR/LSFT/LRSFT):
 - bit35: 1 = 存在立即数操作数; 0 = 无立即数 (此时 bit34~32 必须为 0)
 - bit34: 0 = 立即数占 s1 位置, 1 = 立即数占 s2 位置
 - bit33~32: 保留为 0
 - 因而天然不支持 imm-imm
 - 立即数按无符号值使用, CPU 不做符号扩展
 - 例: "SSUB 4, TPR TPR": tag bit35=1, bit34=0(占 s1 位置), imm=4, immlen=2, s2=TPR, rd=TPR
 - 例: "LSFT 4, original original": tag bit35=1, bit34=0, imm=4, immlen=2, s2=original, rd=original

跳转族(JMP/JZ/JNZ):
 - 立即数目标统一采用相对下一条指令地址(next = 当前指令地址 + 8)的相对形式
 - bit35: 0 = 立即数目标; 1 = 寄存器目标(目标地址为 rd 中的完整地址)
 - 立即数目标时 bit34: 0 = 向前(next + imm), 1 = 向后(next - imm)
 - bit33~32: 保留为 0; 寄存器目标时 bit34~32 保留为 0
 - 汇编器负责计算目标偏移并决定方向, CPU 不做符号扩展
 - JZ/JNZ 的条件值在 s1 寄存器中; 寄存器目标时目标寄存器为 rd

---

### 2.3 碎碎念(Q and A)

1.
 - Q: 如何判断发生了溢出?
 - A: Num_1 > ( Num_1 + Num_2 )

2.
 - Q: 如何模拟其它比较?
 - A:
    >   : val1>val2?1:0
    <=  : !(>)
    ==  : JZ
    <   : !(>+JZ)
    >=  : JZ+>

3.
 - Q: 为什么选了这么非主流的写法?
 - A: 对于我来说, 我并不愿意见到全局变量满天飞的情况,
也很不喜欢传统汇编的 "地址占右边, 接收者放中间" 的操作,
这不仅使得初学者极其难以理解, 也导致语义上和习惯不相符
对于每一个会英语的人来说, "from ... to ..." 应该是刻在习惯里的操作, 所以此方案理论上完全没有任何特殊的记忆成本

4.
 - Q: 更精简化?
 - A: 确实可以...
比如, COPY(MOVE) 就是 `SADD 寄存器A, 0 <接收寄存器>`
LSFT 和 LRSFT 可以用跳转族模拟循环来做
JMP 和 JZ 也完全可以砍掉, 用 JNZ 和 NAND 表达
这样就只剩下了 12 条 op
但是你不觉得那样写的很累很慢吗.... 虽然有伪码和宏, 但是我不觉得全砍掉是什么好主意...

---

### 2.4 其它说明

内存序: 小端序
MMU 和 译码器 必做
硬盘持久化存储: 使用文件模拟物理SSD的行为, 然后以块设备的形式加载进环境
    Disk 自行等待任务队列, CPU 只负责遇到相关命令后投递任务, Disk 操作不阻塞 CPU 自身
    Disk 上前4kb作为保留区存放元数据
输入/输出 : MMIO
Inst 位宽 : 64-bit
寄存器位宽: 64-bit
SIMD      : [PLANING]
SWAR      : [UNPLANED]
不考虑有符号数. CPU 本身就不该认识什么叫"有符号", "无符号",
    它必须只能认识"操作", "内存" 和 "寄存器" (以及立即数),
    CPU 是愚蠢的, 这种有无符号的定义应该由上层软件决定
实模式/保护模式: 采用最小通用两级特权模型 Supervisor / User, 语义见 2.10.
    CPU 不定义操作系统或 syscall 编号; 特权机制只提供通用 CSR/trap/MMU 隔离能力.
HALT: 永久停机, 拦截后续取指; 当前设计不因中断唤醒 HALT.
需要等待中断并可恢复执行时使用 TRAP WAIT, 见 1.5 与 2.10.

[UNSTABLE] 以下为 不确定/不稳定 的设计思路:
 - BooterLoader: 负责初始化内存, 加载 BootLoader 和配置信息
 - BootLoader: 使用本 ISA 汇编语言编写, 由汇编器编译为独立固件镜像; 各段总长度不超过 4kb,
   负责初始化时钟/块设备, 加载后续镜像, 并调整 NIP

---

### 2.5 配置信息

文档中的"真机"均指当前 Windows 主机.
配置以固定偏移的裸二进制文件存放(小端序, 固定 2048 字节):

| 偏移    | 大小 | 字段                      | 说明                                                                  |
|---------|------|---------------------------|-----------------------------------------------------------------------|
| `0x000` | 8    | `memory_size`             | CPU 总内存量(字节), `uint64`, 64-bit 地址上界, 稀疏按页分配            |
| `0x008` | 8    | `reset_vector`            | 复位后 `NIP` 指向地址, 客户机物理字节地址, `uint64`, 8 字节对齐       |
| `0x010` | 8    | `bootloader_load_address` | BootLoader 装入客户机内存的物理地址, `uint64`, 8 字节对齐             |
| `0x018` | 8    | 保留                      | 填 0                                                                  |
| `0x020` | 1024 | `bootloader_path`         | BootLoader 独立文件在真机(Windows)上的路径, UTF-8, NUL 结尾, 剩余补 0 |
| `0x420` | 512  | `keyboard_firmware_path`  | 键盘控制器固件独立文件路径, UTF-8, NUL 结尾, 剩余补 0; 首字节 0 表示未安装固件 |
| `0x620` | 8    | `mmio_base`               | MMIO 窗口基址, `uint64`, 4 KiB 对齐; 0 表示默认 `0x10000000`          |
| `0x628` | 8    | 保留                      | 填 0                                                                  |
| `0x630` | 8    | `nic_backend`             | NIC 后端: 0 无, 1 loopback, 2 udp-vnet, 3 user-mode NAT               |
| `0x638` | 8    | `nic_mac`                 | NIC MAC 地址, 低 48 位; 0 表示默认 `02:00:00:00:00:01`, 须为单播       |
| `0x640` | 8    | `nat_guest_ip`            | NAT 客户机地址; 0 表示 `192.168.76.2`                                |
| `0x648` | 8    | `nat_gateway_ip`          | NAT 网关地址; 0 表示 `192.168.76.1`                                  |
| `0x650` | 8    | `nat_netmask`             | NAT 子网掩码; 0 表示 `255.255.255.0`                                 |
| `0x658` | 8    | `nat_dns_ip`              | DNS 上游地址; 0 表示自动取宿主 DNS (失败回退 `8.8.8.8`)               |
| `0x660` | 8    | `nat_dns_port`            | DNS 上游端口; 0 表示 53                                              |
| `0x668` | 8    | `vnet_bind_ip`            | udp-vnet 绑定地址; 0 表示 `127.0.0.1`                                 |
| `0x670` | 8    | `vnet_bind_port`          | udp-vnet 绑定端口 (须显式非 0, 冲突时启动失败)                       |
| `0x678` | 8    | `vnet_peer_ip`            | udp-vnet 对端地址; 0 表示不发送                                      |
| `0x680` | 8    | `vnet_peer_port`          | udp-vnet 对端端口                                                    |
| `0x688` | 24   | 保留                      | 填 0                                                                  |
| `0x6A0` | 256  | `port_map[16]`            | NAT 入站端口映射定长表, 每项 16 字节                                 |
| `0x7A0` | 96   | 保留                      | 填 0                                                                  |

IPv4 地址字段以 64-bit 字存放 32-bit 主机序地址值 (例如 `192.168.76.1` = `0xC0A84C01`).
端口映射项布局: `+0` 协议 (`1`=TCP, `2`=UDP, `0`=空项), `+2` 宿主端口 (u16), `+4` 客户机端口
(u16), `+8` 客户机地址 (u32, 0 表示 `nat_guest_ip`), 其余填 0. 重复的 (协议, 宿主端口)
视为配置错误; 后端绑定端口冲突时模拟器启动失败, 不自动改用其它端口.

BooterLoader 使用约定:
 - `memory_size` 取 1..2^64-1, 作为 64-bit 物理地址上界; 内存稀疏按 4 KiB 页按需分配
 - `reset_vector` 与 `bootloader_load_address` 需 8 字节对齐且位于内存范围内
 - 读取 `bootloader_path` 指向的 Windows 独立文件作为 BootLoader 镜像(与磁盘无关)
 - BootLoader 镜像按 2.6 镜像格式解析; 各段总长度不超过 4kb, 装入范围不得超过 `memory_size`,
   且不得覆盖启动信息块 (`0x0000..0x003F`)
 - 需有段起始于 `bootloader_load_address`, 且 `reset_vector` 位于某个已加载段内
 - 将各段装入客户机内存(BSS 段清零), 并将 CPU 的 `NIP` 设为 `reset_vector` 后启动
 - `keyboard_firmware_path` 由模拟器在初始化键盘控制器时使用; 首字节为 0 时不装载固件,
   控制器保持静默(兼容旧配置)
 - `mmio_base` 需 4 KiB 对齐且不得导致窗口地址回绕; MMIO 窗口地址优先于同地址 RAM
 - `nic_backend`/NIC 参数与端口映射由模拟器初始化网卡后端时使用; 端口映射冲突或后端端口
   绑定失败时启动失败

BooterLoader 在启动前还会向客户机物理地址 `0x0000` 写入 64 字节启动信息块 (Boot Info):
| 偏移   | 大小 | 字段                                                    |
|--------|------|---------------------------------------------------------|
| `0x00` | 8    | magic, 固定为 `"WINDBOOT"`                              |
| `0x08` | 8    | version = 1                                             |
| `0x10` | 8    | `memory_size`                                           |
| `0x18` | 8    | `mmio_base` (实际生效的 MMIO 基址, 已应用默认值)        |
| `0x20` | 8    | `mmio_size` (MMIO 窗口总长度, 固定 `0x10000`)           |
| `0x28` | 40   | 保留, 填 0                                              |

BootLoader 与 guest 库通过读取 `0x18` 获取 MMIO 基址 (例如 `SADD 0x18, MR MR` / `LOAD MR MR`),
不再假定固定基址.

---

### 2.6 镜像格式

汇编器输出镜像容器(小端序), 包含头部、段表与已初始化段数据:

头部(32 字节):
| 偏移 | 大小 | 字段 |
|---|---|---|
| `0x00` | 8 | magic, 固定为 `"RWINDIMG"` |
| `0x08` | 4 | version = 1 |
| `0x0C` | 4 | segment_count |
| `0x10` | 8 | entry_address |
| `0x18` | 8 | 保留, 填 0 |

段表项(每个 32 字节):
| 偏移 | 大小 | 字段 |
|---|---|---|
| `0x00` | 8 | start_address, 客户机物理起始地址 |
| `0x08` | 8 | length, 段字节长度 |
| `0x10` | 8 | file_offset, 数据在文件中的偏移(BSS 段为 0) |
| `0x18` | 4 | flags: R=1, W=2, X=4, BSS=8, OCCUPIES_FILE=16, USER=32 |
| `0x1C` | 4 | 保留, 填 0 |

段数据紧跟在段表之后按段表顺序存放; 已初始化段的数据负载按 8 字节对齐填充,
不占文件的 BSS 段不写入数据.

`USER=32` 表示该段映射为 MMU 用户可访问区域 (映射到 MMU 权限 USER=8);
未设置该位的段仅 Supervisor 可访问.
汇编器语法:
 - `@[code]` 默认 RX; `@[code(user=true)]` 额外带 USER 标志
 - `@[data(..., permission="...")]` 权限字符串可由 `r/w/x/u` 字母组合,
   例如 `"urw"`、`"ux"`、`"urx"`; BSS (`init=false`) 仍要求读写位且可带 `u`.

---

### 2.7 MMIO 与设备

MMIO 窗口基址来自配置 `mmio_base` (默认 `0x10000000`), 整个窗口长 `0x10000` 字节
(16 个 `0x1000` 字节设备窗口); 各设备窗口相对基址的偏移如下:
 - 终端设备: 基址 + `0x0000`
 - 时钟设备: 基址 + `0x1000`
 - MMU 配置设备: 基址 + `0x2000`
 - 中断控制器 `INTC`: 基址 + `0x3000`
 - 键盘控制器: 基址 + `0x4000`
 - RTC 设备: 基址 + `0x5000`
 - 网卡设备 `NIC`: 基址 + `0x6000`
若 `mmio_base` 与 RAM 重叠, MMIO 窗口优先, 对应 RAM 区域被遮蔽.
guest 侧代码应从启动信息块 `0x18` 读取实际 MMIO 基址 (见 2.5).

终端设备(主机侧通过 Terminal 抽象输出, 不使用 printf/串口直写):
 - `0x00` TX: 写 64-bit, 低 8-bit 作为一个字符输出
 - `0x08` STATUS: 读 64-bit, bit0 恒为 1(就绪)
 - `0x10` ROWS: 只读 64-bit, 主机终端可见行数; 每次读取时重新查询主机, 非控制台或查询失败时回退 24
 - `0x18` COLUMNS: 只读 64-bit, 主机终端可见列数; 每次读取时重新查询主机, 非控制台或查询失败时回退 80

时钟(晶振)设备:
| 偏移 | 寄存器 | 说明 |
|---|---|---|
| `0x00` | `FREQUENCY` | 读写, 晶振频率(Hz) |
| `0x08` | `CONTROL` | 读写, bit0 启用; bit1 写 1 复位计数器(自清零); bit2 允许定时器中断(IRQ_ENABLE) |
| `0x10` | `TICKS` | 只读, 启用后按主机单调时钟累计的 tick 数 |
| `0x18` | `COMPARE` | 读写, 定时器比较值; 写入即武装一次 one-shot |

定时器语义: 当计数器启用且 `CONTROL.IRQ_ENABLE=1` 且已武装且 `TICKS >= COMPARE` 时,
设备向 INTC 的 TIMER 线产生一次边沿事件并解除武装; 多次触发需软件重新写 COMPARE 武装.
`COMPARE` 基于主机单调时钟异步触发; 确定性测试可用 INTC 的 TRIGGER 寄存器.

MMU 配置设备(供客户机软件登记保护区域):
| 偏移 | 寄存器 | 说明 |
|---|---|---|
| `0x00` | `START` | 待登记区域起始地址 |
| `0x08` | `LENGTH` | 待登记区域长度 |
| `0x10` | `PERMISSIONS` | R=1, W=2, X=4, USER=8 |
| `0x18` | `COMMAND` | 写 1 添加区域, 写 2 清空全部区域 |
| `0x20` | `STATUS` | 0 成功, 1 参数无效, 2 区域表已满 |
| `0x28` | `REGION_COUNT` | 只读, 当前已登记区域数 |

中断控制器 `INTC` (中断线 0=Timer, 1=Disk, 2=Software, 3=Keyboard, 4=RTC, 5=NIC; 低 6 位有效):
| 偏移 | 寄存器 | 说明 |
|---|---|---|
| `0x00` | `PENDING` | 只读, 锁存的待处理中断线位图 |
| `0x08` | `ENABLE` | 读写, 每条线独立屏蔽; 仅低 6 位有效 |
| `0x10` | `CLEAR` | 只写, 写 1 清除对应 pending 位 (W1C); 读视为设备错误 |
| `0x18` | `TRIGGER` | 只写, 写 1 置位对应 pending 位; 读视为设备错误 |

INTC 读寄存器无任何副作用; CPU 进入中断不会自动清 pending, 必须由软件 W1C.
固定优先级为线号越小越高 (Timer > Disk > Software > Keyboard > RTC > NIC).
SSD 完成时先写回完成状态(release 序), 再向 Disk 线 (line 1) 发出边沿回调.
键盘控制器在输出字节成功入队时向 Keyboard 线 (line 3) 发出边沿.
RTC 在匹配中断状态 MIS 由 0 变 1 时向 RTC 线 (line 4) 发出边沿.
NIC 在中断原因置位且屏蔽打开、经 ITR 合并节流后向 NIC 线 (line 5) 发出边沿.

键盘控制器设备 (基址 + `0x4000`; 含独立 Wind MCU 与可替换固件):
| 偏移 | 寄存器 | 说明 |
|---|---|---|
| `0x00` | `DATA` | 只读, 弹出并返回输出 FIFO 队首字节; FIFO 为空返回 0 |
| `0x08` | `STATUS` | 只读; bit0 DATA_READY, bit1 OVERRUN, bit2 ENABLED, bit3 IRQ_ENABLED |
| `0x10` | `CONTROL` | 读写; bit0 ENABLE, bit1 IRQ_ENABLE, bit2 FLUSH(写 1 清空 FIFO 与 OVERRUN, 读为 0) |

- 复位后 `ENABLE=0`, `IRQ_ENABLE=0`, FIFO 为空; 输出 FIFO 容量 1 MiB (1048576 字节).
- 宿主按键事件在控制器内排队(容量 1 MiB, 131072 个 8 字节事件); `ENABLE=0` 时不向 MCU 呈现事件, 固件输出也被丢弃;
  启用后固件继续处理已排队事件. FIFO 满时丢弃新字节并置 `OVERRUN`(保持到 `FLUSH`).
- 只要有字节入队且 `IRQ_ENABLE=1`, 控制器向 INTC Keyboard 线 (line 3) 发边沿;
  中断 pending 需软件写 INTC `CLEAR` W1C 清除.
- 控制器内置独立 Wind MCU (内存 16 KiB), 在模拟器主循环中确定性步进执行固件;
  固件为独立 `RWINDIMG` 镜像, 入口须位于可执行段内, 各段总长度不超过 8 KiB;
  固件路径来自配置 `keyboard_firmware_path`, 更换镜像文件与配置路径即可替换烧录内容.
- 控制器 MCU 的私有 MMIO 基址固定为 `0x10000000` (与 guest 的 `mmio_base` 无关):
  `0x00 STATUS` (bit0 宿主事件就绪);
  `0x08 EVENT` (读, 弹出打包的宿主按键事件); `0x10 OUTPUT` (写, 低 8-bit 进入 guest 输出 FIFO).
- `EVENT` 位域: bit0..15 unicode (UTF-16 code unit); bit16..23 virtual key;
  bit24..31 modifiers (SHIFT=1, CTRL=2, ALT=4); bit32 key-up (1=释放).
  默认固件忽略 key-up, 将 unicode 编码为 UTF-8(代理对合并, 孤立代理项替换为 U+FFFD),
  并把特殊 virtual key 映射为终端序列.
- 主机侧在固件已装载时把终端输入切为 raw 模式(关闭行缓冲、回显与信号处理), 退出时恢复;
  重定向 stdin 按字节流送入同一事件队列. 输入回显与行编辑由 guest 软件负责.
  固件路径为空时控制器 MMIO 正常存在, 但不会产生输入数据.

RTC 设备 (基址 + `0x5000`; 64-bit 对齐寄存器):
| 偏移 | 寄存器 | 访问 | 说明 |
|---|---|---|---|
| `0x00` | `DR` | 只读 | 64-bit 当前秒计数 (Unix epoch 秒) |
| `0x08` | `MR` | 读写 | 64-bit 匹配值 |
| `0x10` | `LR` | 只写 | 装载计数并重置秒内相位; 读视为设备错误 |
| `0x18` | `CR` | 读写 | bit0 `RTCEN` 计数使能 |
| `0x20` | `IMSC` | 读写 | bit0 匹配中断屏蔽 |
| `0x28` | `RIS` | 只读 | bit0 原始匹配标志 |
| `0x30` | `MIS` | 只读 | bit0 = `RIS & IMSC` |
| `0x38` | `ICR` | 只写 | bit0 W1C 清 RIS; 读视为设备错误 |

- 上电读取宿主 UTC 一次, 保存 `base_seconds`、单调锚点与锚点秒内余数; `DR = base + floor((now - anchor + frac) / 1s)`,
  惰性计算. `LR` 写入使 `base = value`, 重置锚点与秒内余数, 下一次进位在写入后 1 秒.
- `RTCEN=0` 锁存整秒与余数并冻结; 重新使能后恢复该余数并重置锚点, 不重复不丢失.
- 比较器在 DR 进位等于 `MR` 或写入 `MR` 等于当前 `DR` 时置 `RIS` (一次性); `MR` 不自动清除;
  清 `RIS` 后仍相等不再次置位. `MR` 小于当前 `DR` 时等待 64-bit 回绕.
- `MIS` 由 0 变 1 时向 INTC RTC 线 (line 4) 发边沿, 读寄存器不产生额外边沿.
- 闹钟由后台条件变量按计算出的宿主到期时刻阻塞等待, 无闹钟时零唤醒.

NIC 设备 (基址 + `0x6000`; 64-bit 对齐寄存器; 单队列实现, 队列块按索引与固定步长 `0x80` 排列, 预留多队列):
| 偏移 | 寄存器 | 访问 | 说明 |
|---|---|---|---|
| `0x00` | `MAC_ADDR` | 读写 | MAC 地址低 48 位 |
| `0x08` | `CTRL` | 读写 | bit0 TX_ENABLE, 1 RX_ENABLE, 2 PROMISCUOUS, 3 ALL_MULTICAST, 4 BROADCAST, 5 VLAN_STRIP, 6 VLAN_FILTER; bit7 RESET (只写自清, 清队列/表/统计/中断状态, 保留 MAC 与链路) |
| `0x10` | `STATUS` | 只读 | bit0 LINK_UP, bit1 TX_QUEUE_ENABLED, bit2 RX_QUEUE_ENABLED |
| `0x18` | `ICR` | 读写 W1C | 中断原因位图; 读无副作用, 写 1 清除 |
| `0x20` | `IMS` | 读写 | 中断屏蔽: 读返回掩码, 写置位 |
| `0x28` | `IMC` | 只写 | 写 1 清除掩码位; 读视为设备错误 |
| `0x30` | `ICS` | 只写 | 写 1 置位中断原因; 读视为设备错误 |
| `0x38` | `ITR` | 读写 | 中断合并节流 (微秒, 0 关闭) |
| `0x40` | `CAP` | 只读 | bit0..7 队列数 (`1`), bit8..15 最大队列数 (`4`), bit16..31 队列块步长 (`0x80`) |
| `0x100` | `UNICAST_TABLE` | 读写 | 8 项单播精确地址表, 每项 64-bit 低 48 位 |
| `0x140` | `MULTICAST_TABLE` | 读写 | 8 项多播精确地址表, 每项 64-bit 低 48 位 |
| `0x180` | `MULTICAST_HASH` | 读写 | 256-bit 多播哈希表 (4 × 64-bit) |
| `0x200` | `QUEUE[q]` | 读写 | 队列控制块, `q * 0x80`; 仅 q < CAP 队列数有效 |
| `0x400` | `VLAN_FILTER` | 读写 | 4096-bit VLAN 过滤位图 (64 × 64-bit, 按 VID 索引) |
| `0x600` | `STATS` | 只读 | 统计寄存器组 (见下) |

队列控制块寄存器 (相对队列块基址; HEAD 只读, TAIL 为自由递增发布计数):
| 偏移 | 寄存器 | 说明 |
|---|---|---|
| `0x00` | `RX_BASE` | 接收描述符环客户机物理基址, 16 字节对齐 |
| `0x08` | `RX_COUNT` | 描述符数量, 2 的幂 8..4096 |
| `0x10` | `RX_BUF_SIZE` | 每个接收缓冲区字节数 (1..65535) |
| `0x18` | `RX_HEAD` | 只读, 硬件已消费/写回的描述符计数 |
| `0x20` | `RX_TAIL` | 读写, 软件发布的描述符计数, 未消费数不超过 COUNT |
| `0x28` | `RX_CTRL` | bit0 ENABLE |
| `0x30` | `TX_BASE` | 发送描述符环基址, 16 字节对齐 |
| `0x38` | `TX_COUNT` | 发送描述符数量, 2 的幂 8..4096 |
| `0x40` | `TX_HEAD` | 只读, 硬件已消费描述符计数 |
| `0x48` | `TX_TAIL` | 读写, 软件发布的描述符计数 |
| `0x50` | `TX_CTRL` | bit0 ENABLE |
| `0x58` | `CSUM_CTRL` | bit0 TX_ENABLE, bit1 RX_ENABLE |

- 描述符 16 字节, 环 16 字节对齐. Word0 为缓冲区客户机物理地址; Word1:
  bit0..15 LEN, bit16 EOP, bit17 RS, bit18 ERR, bit19 CSUM_ERR, bit20 VLAN, bit21 VLAN_STRIPPED,
  bit22 OVF, bit23 CSUM_OK, bit24..31 CSUM_START, bit32..39 CSUM_OFFSET, bit40..41 CSUM_TYPE
  (0 无, 1 IP, 2 TCP, 3 UDP), bit42..57 VLAN_TCI, bit63 DD. 接收描述符状态位写在 EOP 描述符上.
- DMA 地址检查 `[addr, addr+len)`: 加法不溢出, 不越 `memory_size`, 不与 MMIO 窗口相交;
  环基址 16 字节对齐且环范围合法.
- TX: 从 TX_HEAD 聚合描述符直到 EOP (EOP 描述符提供帧级 CSUM/VLAN 位); CSUM_CTRL.TX_ENABLE 时
  计算并插入 IP 头校验和与 TCP/UDP 校验和 (IPv4/IPv6 伪首部); VLAN 插入在 SA 后加 802.1Q 标签;
  不足 60 字节补零并追加 CRC-32 FCS. 完成后写回 DD (失败置 ERR), 释放序更新 TX_HEAD, 再通知
  后端; 任一描述符 RS=1 时置 TXDW, 出错置 EERR.
- RX: 后端输入带 FCS 的线帧; 顺序为 帧长/FCS -> VLAN (过滤位图按 VID, 未打标按 VID 0;
  可选剥离) -> 目的地址 (混杂 / 广播开关 / 全多播 / 精确多播表 OR 256-bit 哈希 / 本机 MAC 与单播表).
  多播哈希使用 IEEE 802.3 CRC-32, 256-bit 索引 `(crc >> 24) & 0xFF`.
  `CSUM_CTRL.RX_ENABLE` 时验证并回报 `CSUM_OK`/`CSUM_ERR`. 帧按 `RX_BUF_SIZE` 分散写入多个描述符,
  描述符不足时丢弃并置 RXO; 数据与描述符写回后释放序更新 RX_HEAD, 再发 RX 中断边沿.
- 中断原因: bit0 LSC, bit1 EERR; 队列原因每组 4 位位于 bit `8 + queue*4`: TXDW(+0), RX(+1), RXO(+2).
  原因置位且 `IMS` 屏蔽打开时, 仅在该屏蔽有效状态由 0 变 1 时发 INTC NIC 线 (line 5) 边沿;
  `ITR > 0` 时延迟/合并边沿 (后台定时线程), `ITR = 0` 立即触发.
- 统计寄存器 (`0x600 + idx*8`): 0 RX_PACKETS, 1 RX_BYTES, 2 RX_DROPPED, 3 RX_ERRORS,
  4 RX_UNICAST, 5 RX_MULTICAST, 6 RX_BROADCAST, 7 TX_PACKETS, 8 TX_BYTES, 9 TX_DROPPED, 10 TX_ERRORS.
- 后端由 `config.bin` 的 `nic_backend` 选择: loopback 将发送帧直接送回接收路径; udp-vnet 通过
  阻塞 UDP socket 交换带 FCS 的线帧; 默认 user-mode NAT 在进程内后台线程用宿主 socket 实现
  ARP/DHCP/DNS 代理/ICMP echo/UDP 流映射/TCP 代理 (握手/窗口/重传由宿主 socket 与网关维护),
  并按 `port_map` 显式映射入站端口.

CPU 的 64-bit 访存会先检查 MMIO 区域并分派给设备; 未映射或未对齐访问视为错误.
MMIO 只能由 Supervisor 访问; User 访问 MMIO 窗口会触发 MMIO 异常向量(3).
取指不允许来自 MMIO 窗口, 否则同样触发 MMIO 异常.
所有 CPU 访存/设备异常都按 2.10 的异常向量/trap 规则处理.

---

### 2.8 MMU 与内存权限

- 物理地址空间为完整 64-bit (`memory_size` 取 1..2^64-1), 不设 4 GB 上限.
- 内存按 4 KiB 页稀疏分配: 只有被写入或加载的页才占用宿主内存; 页面表只保存已分配页,
  `mmu_add_region` 只登记区间, 不逐页遍历或分配. 未分配页读取返回 0.
  访问范围检查 (`address <= size && length <= size - address`) 先于访问.
- `ADDR` 伪指令与绝对地址重定位支持完整 64-bit 地址; 相对跳转仍为 32-bit 相对位移.
- CPU 复位状态: 16 个寄存器全部清零, `NIP = reset_vector`, `is_halt = false`,
  `STATUS = MODE(Supervisor) | PMODE(Supervisor)`, `IE = 0`, 其余 CSR 清零;
  `MR` 只是普通具名寄存器, 复位为 0 不代表恒为 0; BootLoader 仅能在尚未改写 `MR` 前利用其初值,
  之后任何程序都可以自由读写 `MR`.
- 权限位: `R=1, W=2, X=4, USER=8`.
- **Supervisor 态**:
  - 未登记为受保护区域的内存默认可读写执行;
  - 所有覆盖访问范围的区域都必须包含所需 R/W/X 位 (交集语义).
- **User 态**:
  - 未登记区域默认**无权限**;
  - 访问范围必须被区域完整覆盖, 且每个覆盖该范围的区域都必须包含所需 R/W/X 位
    和 `USER` 位; 任一重叠区域缺少权限或 USER 位即拒绝.
- 段权限映射: IMAGE flags 的 R/W/X 映射到 MMU R/W/X; IMAGE `USER` 位映射到 MMU `USER` 位.
- 取指要求 EXECUTE, 数据读要求 READ, 数据写要求 WRITE; 权限检查按当前 `STATUS.MODE` 选择.
- 所有 CPU 访存/设备/非法指令错误不再直接 abort, 而是按 2.10 进入异常向量;
  只有向量表读取失败/空向量等不可恢复情况进入 double fault 停机,
  置 `is_fault = true`、`is_halt = true` 并记录 `fault` 与 `fault_address`,
  诊断文本通过 Terminal 抽象输出.
- BooterLoader 加载 BootLoader 各段时直接登记权限;
  BootLoader 加载下一阶段各段后通过 MMU 配置设备 MMIO 登记对应段权限 (含 USER 位映射).

---

### 2.9 BootLoader 流程

BootLoader 由本 ISA 汇编编写并由汇编器编译为独立固件镜像(段总长度 ≤4kb),
默认链接在 `0x200` 并由配置中的 `reset_vector` 指向入口:

1. 初始化栈寄存器, 从启动信息块 `0x18` 读取 `mmio_base`, 并初始化时钟 MMIO (`FREQUENCY`, `CONTROL`).
2. 通过终端 MMIO (`mmio_base + 0x0000`) 输出调试横幅.
3. 读取 SSD 逻辑块 0 到头部缓冲区, 解析镜像头部 `segment_count`、`entry_address`
   与段表.
4. 遍历段表: BSS/不占文件段跳过数据复制, 但仍登记段权限; 对占文件段按 8 字节字从磁盘块复制到 `start_address`
   (按需发起 `TRAP DISK READ_D` 并轮询状态字), 复制完成后通过 MMU 配置设备 (`mmio_base + 0x2000`) 登记该段权限
   (R/W/X 位来自 flags 低 3 位, IMAGE USER 位 bit5 映射为 MMU USER 位 bit3).
5. 全部段加载完成后跳转到 `entry_address`.

---

### 2.10 系统控制、特权、异常与中断

#### 2.10.1 命名与术语来源

本节新增名称均按英文全称/体系结构通用术语命名, 不引入操作系统专属语义:

| 名称                           | 来源/全称                       | 说明                                                                                 |
|--------------------------------|---------------------------------|--------------------------------------------------------------------------------------|
| `CSR`                          | **Control and Status Register** | 通用体系结构术语(与 RISC-V CSR 概念同源), 访问 CPU 特殊寄存器                        |
| `CSR GET/SET/XCHG`             | 普通英文 get/set/exchange       | 读/写/原子交换 CSR                                                                   |
| `ERET`                         | **Exception Return**            | 异常返回(与 ARM `ERET`、RISC-V `xRET` 同类控制流指令)                                |
| `STATUS`                       | CPU 状态寄存器                  | 位: `IE`=Interrupt Enable, `PIE`=Previous IE, `MODE`=当前特权, `PMODE`=Previous Mode |
| `EPC`                          | **Exception Program Counter**   | 异常/中断返回地址(通用体系结构术语)                                                  |
| `CAUSE`                        | trap cause                      | 异常/中断原因(同 RISC-V `mcause/scause` 概念)                                        |
| `FAULT_ADDR`                   | fault address                   | 内存/MMIO 异常地址(同 ARM `FAR`/x86 `CR2` 概念)                                      |
| `VECTOR_BASE`                  | vector table base               | 向量表基址                                                                           |
| `SCRATCH`                      | generic scratch register        | 通用暂存 CSR(同 RISC-V `sscratch` 概念); 不是专用内核寄存器, 由软件自行使用          |
| `TRAP SOFT`                    | **Software Trap**               | 通用显式软件陷阱, 不定义 syscall 编号                                                |
| `INTC`                         | **Interrupt Controller**        | 外部中断控制器外设                                                                   |
| `PENDING/ENABLE/CLEAR/TRIGGER` | 普通英文                        | pending 锁存/使能掩码/写 1 清除/软件触发                                             |

#### 2.10.2 编码

- `SYSTEM` kind = `0b0010`, 布局与 TRAP 类似:
  - bit59~56: system op (`SYSTEM_CSR_GET=0`, `SYSTEM_CSR_SET=1`, `SYSTEM_CSR_XCHG=2`, `SYSTEM_ERET=3`)
  - bit55~52: CSR 编号
  - bit43~40: 寄存器操作数 `reg`
  - 其余位(bit51~44, bit39~0)保留必须为 0; 非零视为非法指令异常
- 汇编语法:
  - `CSR GET, csr rd` -> `rd = CSR[csr]`
  - `CSR SET, csr rs` -> `CSR[csr] = rs` (STATUS 按可写位掩码)
  - `CSR XCHG, csr reg` -> 原子交换 `CSR[csr]` 与 `reg`
  - `ERET` 无操作数; `TRAP SOFT` / `TRAP WAIT` 无额外操作数.
- CSR 编号: `STATUS=0`, `EPC=1`, `CAUSE=2`, `FAULT_ADDR=3`, `VECTOR_BASE=4`, `SCRATCH=5`.
  其他编号非法; 非法编号/保留位非零/User 态执行 CSR 均触发非法指令异常(向量 1).

#### 2.10.3 特权级与 STATUS

- 特权级: `User=0`, `Supervisor=1`; 复位后 `MODE=Supervisor`, `PMODE=Supervisor`, `IE=0`, 其余 CSR 清零.
- `STATUS` 位:
  - bit0 `IE`: 全局中断使能(可写)
  - bit1 `PIE`: trap 进入时保存的旧 IE(可写)
  - bit2 `MODE`: 当前特权级(只读; 硬件维护)
  - bit3 `PMODE`: trap 进入时保存的旧 MODE(可写; 供 `ERET` 恢复)
  - 保留位读 0, 写忽略; `STATUS` 写入只影响 `{IE, PIE, PMODE}`.
- `CSR GET/SET/XCHG` 与 `ERET` 仅 Supervisor 可执行; User 执行触发非法指令异常.
- 其它 CSR (`EPC/CAUSE/FAULT_ADDR/VECTOR_BASE/SCRATCH`) 读写完整 64-bit.
- 初入 User 的约定路径: Supervisor 设置 `EPC`, 令 `PMODE=0`/`PIE` 为期望 IE, 然后 `ERET`.

#### 2.10.4 Trap 入口、返回与精确异常

- 同步异常原因向量:

| 向量 | CAUSE 含义                                              | FAULT_ADDR |
|------|---------------------------------------------------------|------------|
| 0    | 保留                                                    | 0          |
| 1    | 非法指令(非法编码/立即数/CSR/特权/User 执行 ERET 等)    | 0          |
| 2    | 内存访问异常(RAM 越界/MMU 拒绝)                         | 访问地址   |
| 3    | MMIO 访问异常(设备错误/未映射/User 访问 MMIO/取指 MMIO) | 访问地址   |
| 4    | 磁盘 trap 投递错误                                      | 0          |
| 5    | `TRAP SOFT` 软件陷阱                                    | 0          |
| 16   | Timer 中断(line 0)                                      | 0          |
| 17   | Disk 完成中断(line 1)                                   | 0          |
| 18   | Software 中断(line 2)                                   | 0          |
| 19   | Keyboard 中断(line 3)                                   | 0          |
| 20   | RTC 中断(line 4)                                        | 0          |
| 21   | NIC 中断(line 5)                                        | 0          |

- `CAUSE` 布局: bit63=1 表示中断, 0 表示同步异常; bit7~0 为向量号; 其余位 0.
- 进入 trap 的硬件动作:
  1. `EPC` = 同步异常时的出错指令地址(取指异常时为取指地址), 或中断时的下一条待执行指令地址;
  2. `CAUSE` = 编码后的向量; `FAULT_ADDR` = 上表地址(其他及中断写 0);
  3. `PIE = IE`, `PMODE = MODE`, `IE = 0`, `MODE = Supervisor`;
  4. 从 `VECTOR_BASE + vector*8` 读取 8 字节小端 handler 地址并写入 `NIP`.
- 向量表读取规则: 必须位于 RAM 且 Supervisor 具有 READ 权限; 不经过 MMIO.
  地址越界/无读权限/项值为 0, 或 handler 地址落在 RAM 外/MMIO 窗口/无 Supervisor EXECUTE 权限,
  视为无可用向量, 进入 **double fault**:
  停机并置 `is_fault/is_halt`, 记录 `fault=CPU_FAULT_TRAP_VECTOR`
  (读向量失败时 `fault_address` 为向量项地址, handler 不可执行时为 handler 地址),
  并通过 Terminal 抽象输出诊断.
- 精确异常: 指令在提交架构状态前完成所有检查; 异常发生时该指令不留下部分寄存器/内存修改
  (`TRAP SOFT` 的 EPC 指向 TRAP 指令自身, 软件需 `EPC += 8` 才跳过).
- 中断在指令边界(取下一条指令前)采样: 仅当 `STATUS.IE=1` 且 INTC `pending & enable` 有对应线,
  选择最低线号对应的向量; CPU 不自动清 pending.
  指令执行中产生的同步异常优先于待处理中断.
- 硬件不自动压栈、不自动切换栈; 硬件仅维护一份 trap CSR 状态. 嵌套需软件在重新开中断前
  自行保存/恢复 trap CSR 状态与全部通用寄存器 (trap frame ABI 由软件/上层定义).
  常用换栈方式: `CSR XCHG, SCRATCH TPR` (需先从 User 进入 Supervisor 后由 stub 执行).
- `ERET` 原子执行: `NIP = EPC`, `IE = PIE`, `MODE = PMODE`; `PIE`/`PMODE` 本身保持不变.
  `ERET` 后的下一条边界重新采样中断.
- `HALT` 永久停止 CPU, 不因中断唤醒.

#### 2.10.5 中断与设备交互

- INTC 寄存器语义见 2.7: 读取无副作用; 边沿事件置 pending 锁存位; 软件通过 CLEAR 写 1 清除;
  CPU 进入中断不清 pending; TRIGGER 可软件置位任意线(用于测试/软件中断);
  `ENABLE` 与 `STATUS.IE` 是两层显式屏蔽; 固定优先级为线号小者优先.
- Timer 线可来自时钟 `COMPARE` one-shot 事件; Disk 线来自 SSD 完成回调
  (先写完成状态, 再置 pending); Software 线可用于纯软件触发; 
  Keyboard 线来自键盘控制器输出 FIFO 入队事件(仅 `IRQ_ENABLE=1` 时).

