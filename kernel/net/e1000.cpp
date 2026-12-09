#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "../pci.h"
#include "../hardware.h"
#include "../Utils.h"
#include "../malloc.h"
#include "virtio-net.h"
#include "e1000.h"
#include "../core.h"

// e1000 寄存器偏移 (基于 BAR0 MMIO)
#define E1000_CTRL     0x00000
#define E1000_STATUS   0x00008
#define E1000_ICR      0x000C0
#define E1000_IMS      0x000D0
#define E1000_IMC      0x000D8
#define E1000_RCTL     0x00100

#define E1000_TCTL     0x00400
#define E1000_TIPG     0x00410
#define E1000_TDBAL    0x03800
#define E1000_TDBAH    0x03804
#define E1000_TDLEN    0x03808
#define E1000_TDH      0x03810
#define E1000_TDT      0x03818

#define E1000_RDBAL    0x02800
#define E1000_RDBAH    0x02804
#define E1000_RDLEN    0x02808
#define E1000_RDH      0x02810
#define E1000_RDT      0x02818
#define E1000_RAL0     0x05400
#define E1000_RAH0     0x05404

// CTRL 寄存器位
#define E1000_CTRL_RST          (1 << 26)
#define E1000_CTRL_SLU          (1 << 6)

// RCTL 寄存器位
#define E1000_RCTL_EN           (1 << 1)
#define E1000_RCTL_BAM          (1 << 15)
#define E1000_RCTL_SECRC        (1 << 26)
#define E1000_RCTL_BSIZE_2048   (0 << 16)

// TCTL 寄存器位
#define E1000_TCTL_EN           (1 << 1)
#define E1000_TCTL_PSP          (1 << 3)
#define E1000_TCTL_CT_SHIFT     4
#define E1000_TCTL_COLD_SHIFT   12

// 中断位
#define E1000_ICR_RXT0          (1 << 7) // 接收中断
#define E1000_ICR_TXDW          (1 << 0) // 发送中断

// TX 描述符命令位
#define E1000_TXD_CMD_EOP       (1 << 0) // End of Packet
#define E1000_TXD_CMD_IFCS      (1 << 1) // Insert FCS/CRC
#define E1000_TXD_CMD_RS        (1 << 3) // Report Status

#define RX_DESC_NUM             32
#define RX_BUF_SIZE             2048
#define TX_DESC_NUM             32
#define TX_BUF_SIZE             2048

#pragma pack(1)
struct e1000_rx_desc {
    uint64_t addr;
    uint16_t length;
    uint16_t checksum;
    uint8_t status;
    uint8_t errors;
    uint16_t special;
};

struct e1000_tx_desc {
    uint64_t addr;
    uint16_t length;
    uint8_t cso;
    uint8_t cmd;
    uint8_t status;
    uint8_t css;
    uint16_t special;
};
#pragma pack()

static volatile uint32_t* g_mmio_base = 0;
static struct e1000_rx_desc* g_rx_ring = 0;
static uint8_t* g_rx_buffers = 0;
static uint16_t g_rx_cur = 0;

static struct e1000_tx_desc* g_tx_ring = 0;
static uint8_t* g_tx_buffers = 0;
static uint16_t g_tx_cur = 0;
static uint16_t g_tx_clean_cur = 0; // 专门用于处理发送完成中断的游标

static uint32_t g_nic_dev = 0;

static inline uint32_t e1000_read(uint32_t reg) {
    return *(volatile uint32_t*)((uint8_t*)g_mmio_base + reg);
}
static inline void e1000_write(uint32_t reg, uint32_t val) {
    *(volatile uint32_t*)((uint8_t*)g_mmio_base + reg) = val;
}

void __declspec(naked) NetcardInterruptProc(LIGHT_ENVIRONMENT* stack) {
    __asm {
        pushad
        push ds
        push es
        push fs
        push gs
        push ss

        push esp
        sub esp, 4
        push ebp
        mov ebp, esp
        sub esp, NATIVE_STACK_LIMIT

        mov eax, KERNEL_MODE_DATA
        mov ds, ax
        mov es, ax
        MOV FS, ax
        MOV GS, AX
        mov ss, ax
    }

    {
        e1000_handler();
        EOICommand(INTR_8259_SLAVE + 1);
    }

    __asm {
        mov esp, ebp
        pop ebp
        add esp, 4
        pop esp

        pop ss
        pop gs
        pop fs
        pop es
        pop ds
        popad

        iretd
    }
}

int e1000_init() {
    char szout[256];
    DWORD regs[16];
    DWORD dev = 0, vd = 0;

    getPciDevBasePort(regs, 0x0200, &dev, &vd);
    g_nic_dev = dev;

    uint16_t vendor_id = vd & 0xFFFF;
    uint16_t device_id = (vd >> 16) & 0xFFFF;

    if (vendor_id != 0x8086) return -1;
    if (device_id != 0x100E && device_id != 0x100F && device_id != 0x1001 && device_id != 0x1004) return -1;
    if (regs[0] & 1) return -1;

    uint32_t mmio_phys = regs[0] & 0xFFFFFFF0;
    outportd(0xCF8, g_nic_dev + 4);
    uint32_t cmd = inportd(0xCFC);
    cmd |= 0x0007;
    outportd(0xCFC, cmd);

    g_mmio_base = (volatile uint32_t*)mmio_phys;
    __printf(szout, "e1000 (Device %x) MMIO Base: 0x%x\r\n", device_id, mmio_phys);

    // 1. 复位设备
    e1000_write(E1000_CTRL, e1000_read(E1000_CTRL) | E1000_CTRL_RST);
    for (volatile int i = 0; i < 1000000; i++);
    e1000_write(E1000_IMC, 0xFFFFFFFF);
    e1000_read(E1000_ICR);

    // 强制关闭接收
    e1000_write(E1000_RCTL, 0);

    // ================== 初始化 RX 环 ==================
    g_rx_ring = (struct e1000_rx_desc*)__kMalloc(sizeof(struct e1000_rx_desc) * RX_DESC_NUM);
    g_rx_buffers = (uint8_t*)__kMalloc(RX_BUF_SIZE * RX_DESC_NUM);
    if (!g_rx_ring || !g_rx_buffers) return -1;

    for (int i = 0; i < sizeof(struct e1000_rx_desc) * RX_DESC_NUM; i++) ((uint8_t*)g_rx_ring)[i] = 0;
    for (int i = 0; i < RX_DESC_NUM; i++) {
        uint64_t buf_phys = (uint64_t)virt_to_phys(g_rx_buffers + (i * RX_BUF_SIZE));
        g_rx_ring[i].addr = buf_phys;
        g_rx_ring[i].status = 0;
    }

    uint64_t rx_ring_phys = (uint64_t)virt_to_phys(g_rx_ring);
    e1000_write(E1000_RDBAL, (uint32_t)(rx_ring_phys & 0xFFFFFFFF));
    e1000_write(E1000_RDBAH, 0);
    e1000_write(E1000_RDLEN, sizeof(struct e1000_rx_desc) * RX_DESC_NUM);

    // 【极其关键】初始化 RDH 和 RDT
    e1000_write(E1000_RDH, 0);
    e1000_write(E1000_RDT, RX_DESC_NUM - 1);

    // 读取 MAC
    uint32_t ral = e1000_read(E1000_RAL0);
    uint32_t rah = e1000_read(E1000_RAH0);
    __printf(szout, "e1000 MAC: %x-%x-%x-%x-%x-%x\r\n",
        ral & 0xFF, (ral >> 8) & 0xFF, (ral >> 16) & 0xFF, (ral >> 24) & 0xFF, rah & 0xFF, (rah >> 8) & 0xFF);

    // 【极其关键】最后一步开启接收器！开启混杂模式 + BAM + SECRC
    e1000_write(E1000_RCTL, E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_SECRC | E1000_RCTL_BSIZE_2048 | (1 << 3) | (1 << 4));
    // 开启接收，强制允许混杂，并设置 BSIZE 为 2048
    //e1000_write(E1000_RCTL, 0x0400801A);
    // ================== 初始化 TX 环 ==================
    g_tx_ring = (struct e1000_tx_desc*)__kMalloc(sizeof(struct e1000_tx_desc) * TX_DESC_NUM);
    g_tx_buffers = (uint8_t*)__kMalloc(TX_BUF_SIZE * TX_DESC_NUM);
    if (!g_tx_ring || !g_tx_buffers) return -1;

    for (int i = 0; i < sizeof(struct e1000_tx_desc) * TX_DESC_NUM; i++) ((uint8_t*)g_tx_ring)[i] = 0;
    for (int i = 0; i < TX_DESC_NUM; i++) {
        uint64_t buf_phys = (uint64_t)virt_to_phys(g_tx_buffers + (i * TX_BUF_SIZE));
        g_tx_ring[i].addr = buf_phys;
        g_tx_ring[i].status = 1; // 1 表示空闲
    }

    e1000_write(E1000_TCTL, 0);
    uint64_t tx_ring_phys = (uint64_t)virt_to_phys(g_tx_ring);
    e1000_write(E1000_TDBAL, (uint32_t)(tx_ring_phys & 0xFFFFFFFF));
    e1000_write(E1000_TDBAH, 0);
    e1000_write(E1000_TDLEN, sizeof(struct e1000_tx_desc) * TX_DESC_NUM);
    e1000_write(E1000_TDH, 0);
    e1000_write(E1000_TDT, 0);

    uint32_t tctl = E1000_TCTL_EN | E1000_TCTL_PSP | (0x10 << E1000_TCTL_CT_SHIFT) | (0x40 << E1000_TCTL_COLD_SHIFT);
    e1000_write(E1000_TCTL, tctl);
    e1000_write(E1000_TIPG, 0x0060200A);

    // ================== 配置中断 ==================
    e1000_write(E1000_IMC, 0xFFFFFFFF);
    e1000_read(E1000_ICR);
    e1000_write(E1000_IMS, E1000_ICR_RXT0 | E1000_ICR_TXDW);

    int id = *(DWORD*)(LOCAL_APIC_BASE + 0x20) >> 24;
    IntTrapGateDescriptor* descriptor = (IntTrapGateDescriptor*)g_idt_base[id];
    makeIntGateDescriptor((DWORD)NetcardInterruptProc, KERNEL_MODE_CODE, 3, descriptor + INTR_8259_SLAVE + 1);

    // 【安全】去掉死等，打印链路状态即可
    __printf(szout, "e1000 STATUS: 0x%x\r\n", e1000_read(E1000_STATUS));

    // 清空残留中断
    e1000_read(E1000_ICR);
    __printf(szout, "e1000 Init complete!\r\n");

    // 测试发一个 ARP
    test_send_arp();
    __printf(szout, "ARP Sent! Start Polling...E1000_STATUS:%x,E1000_RCTL:%x\r\n", 
        e1000_read(E1000_STATUS), e1000_read(E1000_RCTL));

    // ================== 关键测试点 1：强制唤醒链路 ==================
    e1000_write(E1000_CTRL, e1000_read(E1000_CTRL) | E1000_CTRL_SLU);
    for (volatile int i = 0; i < 10000000; i++); // 延时等待链路建立
    __printf(szout, "STATUS after SLU: 0x%x\r\n", e1000_read(E1000_STATUS));

    // ================== 关键测试点 2：打印物理地址 ==================
    rx_ring_phys = (uint64_t)virt_to_phys(g_rx_ring);
    uint64_t rx_buf_phys = (uint64_t)virt_to_phys(g_rx_buffers);
    __printf(szout, "RX Ring Phys: 0x%x, Buf Phys: 0x%x\r\n", (uint32_t)rx_ring_phys, (uint32_t)rx_buf_phys);
    __printf(szout, "RDBAL: 0x%x, RDLEN: 0x%x, RDT: 0x%x\r\n", e1000_read(E1000_RDBAL), e1000_read(E1000_RDLEN), e1000_read(E1000_RDT));

    // 在你的 `test_send_arp();` 之后：
    __printf(szout, "Start Polling...\r\n");
    int count = 0;
    while (1) {
        break;
        count++;
        for (int i = 0; i < RX_DESC_NUM; i++) {
            if (g_rx_ring[i].status & 0x01) {
                __printf(szout, "!!! FOUND PACKET at index %d, len=%d !!!\r\n", i, g_rx_ring[i].length);
                g_rx_ring[i].status = 0;
                e1000_write(E1000_RDT, i);
            }
        }
        if (count % 5000000 == 0) {
            __printf(szout, "Polling loop is alive...\r\n");
            count = 0;
        }
    }

    return 0;
}


void test_send_arp() {
    uint8_t arp_packet[] = {
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, // 目的 MAC：广播
        0x08, 0x00, 0x27, 0x74, 0x03, 0x59, // 源 MAC：你自己的网卡 MAC
        0x08, 0x06,                         // 类型：ARP (0x0806)
        0x00, 0x01,                         // 硬件类型：以太网
        0x08, 0x00,                         // 协议类型：IPv4
        0x06, 0x04,                         // MAC长度 6，IP长度 4
        0x00, 0x01,                         // 操作码：ARP 请求
        0x08, 0x00, 0x27, 0x74, 0x03, 0x59, // 发送端 MAC
        192, 168, 1, 100,                   // 发送端 IP (随便填个同网段)
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // 目标 MAC (全0)
        192, 168, 1, 1                      // 目标 IP (比如你的网关)
    };
    // 包长 42 字节 (以太网头 14 + ARP 载荷 28)
    e1000_send_packet(arp_packet, 42);
}

void e1000_send_packet(uint8_t* data, uint16_t len) {
    if (len > TX_BUF_SIZE) return;

    uint8_t* tx_buf = g_tx_buffers + (g_tx_cur * TX_BUF_SIZE);
    for (int i = 0; i < len; i++) tx_buf[i] = data[i];

    g_tx_ring[g_tx_cur].length = len;
    g_tx_ring[g_tx_cur].status = 0;
    g_tx_ring[g_tx_cur].cmd = E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS | E1000_TXD_CMD_RS;

    g_tx_cur = (g_tx_cur + 1) % TX_DESC_NUM;
    e1000_write(E1000_TDT, g_tx_cur);
}

void e1000_handler(void) {
    char szout[256];

    // 读清 ICR 标志
    uint32_t icr = e1000_read(E1000_ICR);
    if (icr == 0) return;

    // --- 处理接收 ---
    if (icr & E1000_ICR_RXT0) {
        int max_process = 32; // 防中断风暴
        
        // 循环：只要状态位是 1（DD 位），说明有包
        for (int i = 0; i < TX_DESC_NUM; i++) {
            //__printf(szout, "status:%d\r\n", g_rx_ring[g_rx_cur].status);
            if (g_rx_ring[i].status & 0x01 ) {
                uint16_t len = g_rx_ring[i].length;

                // 打印包长（确保这个能打印出来！）
                __printf(szout, "e1000 RX: packet len=%d\r\n", len);

                // 释放描述符
                g_rx_ring[i].status = 0;
                g_rx_ring[i].length = 0;

                // 推进游标
                uint16_t old_cur = i;
                g_rx_cur = (i + 1) % RX_DESC_NUM;

                // 最重要的一句：把空位还给网卡！
                e1000_write(E1000_RDT, old_cur);
            }
        }
    }

    // --- 处理发送完成 ---
    if (icr & E1000_ICR_TXDW) {
        //__printf(szout, "status:%d\r\n", g_tx_ring[g_tx_cur].status);
        // 顺着 g_tx_clean_cur 清理发送完成的描述符
        while (g_tx_ring[g_tx_clean_cur].status & 0x01) {
            __printf(szout, "e1000 TX done: len=%d\r\n", g_tx_ring[g_tx_clean_cur].length);

            // 清理完毕，游标往后走
            g_tx_clean_cur = (g_tx_clean_cur + 1) % TX_DESC_NUM;

            // 如果清理到了当前正在用的位置，说明发完了
            if (g_tx_clean_cur == g_tx_cur) break;
        }
    }
}