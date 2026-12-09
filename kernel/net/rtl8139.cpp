#include "rtl8139.h"
#include "../pci.h"
#include "../hardware.h"
#include "../Utils.h"
#include "../malloc.h" // 确保你有 alloc_dma_pages 或类似的函数

unsigned char gMac[6] = { 0 };
uint16_t g_nic_iobase = 0;
int g_nic_dev = 0;

// 接收缓冲区改为指针
#define RX_BUF_SIZE 8192 + 16 + 1500 // RTL8139 要求接收缓冲区大小 = 8K + 16(头部) + 1500(预留)
uint8_t* rx_buffer8139 = 0;

void GetNicMac() {
    for (int i = 0; i < 6; i++) {
        gMac[i] = inportb(g_nic_iobase + i);
    }
}

int rtl8139_init(uint16_t io_base) {
    char szout[256];

    // 1. 开启 PCI 的 I/O 空间、内存空间和 DMA (Bit 0, 1, 2)
    outportd(0xcf8, g_nic_dev + 4);
    DWORD v = inportd(0xcfc);
    v = v | 0x7;
    outportd(0xcfc, v);

    // 2. 唤醒网卡 (解除睡眠状态)
    outportb(io_base + 0x52, 0x0);

    // 3. 软复位网卡
    outportb(io_base + 0x37, 0x10);
    // 加超时限制，防止死机
    int timeout = 100000;
    while ((inportb(io_base + 0x37) & 0x10) != 0 && timeout > 0) {
        timeout--;
    }
    if (timeout <= 0) {
        __printf(szout, "RTL8139 reset timeout!\r\n");
        return -1;
    }

    // 4. 申请 DMA 接收缓冲区 (必须是物理连续内存)
    // 假设你有类似 __kMalloc 能够返回物理地址，且未开启分页。
    // 如果你开启了分页，这里必须用 virt_to_phys() 转换！
    rx_buffer8139 = (uint8_t*)__kMalloc(RX_BUF_SIZE);
    if (!rx_buffer8139) {
        __printf(szout, "RTL8139 alloc rx buffer failed!\r\n");
        return -1;
    }

    // 5. 设置接收缓冲区物理地址
    uint32_t rx_buf_phys = (uint32_t)rx_buffer8139;
    outportd(io_base + 0x30, rx_buf_phys); // RBSTART

    // 6. 配置接收控制寄存器 (RCR)
    // 0xF = 接收所有包 (无限制)，0x0000000F 是最暴力的调试模式
    // 如果你想过滤坏包，可以用 0x00000F8F
    outportd(io_base + 0x44, 0x0000000F); // RCR

    // 7. 配置发送控制寄存器 (TCR) - 可选，配置为默认即可
    outportd(io_base + 0x40, 0x03000700); // TCR (IFG=3, 默认)

    // 8. 关闭中断掩码 (先关掉，防止未挂载中断时引发蓝屏/崩溃)
    // 等中断处理函数完善后，改成 outportw(io_base + 0x3C, 0x0005);
    outportw(io_base + 0x3C, 0x0000); // IMR

    // 9. 启动网卡 (设置 CR 寄存器的 RE 和 TE 位)
    // RTL8139 的 CR 寄存器：Bit 3=RE(接收使能), Bit 2=TE(发送使能)
    outportb(io_base + 0x37, 0x0C);

    // 10. 清除掉可能残留的中断标志
    inportw(io_base + 0x3E); // ISR

    __printf(szout, "RTL8139 init OK at IO base: 0x%x, rx_buf: 0x%x\r\n", io_base, rx_buf_phys);
    return 0;
}

int initNIC() {
    char szout[256];
    DWORD regs[16];
    DWORD dev = 0;
    DWORD vd = 0;

    // 假设 getPciDevBasePort 拿到了设备的 BAR0 和 dev 信息
    int ret = getPciDevBasePort(regs, 0x0200, &dev, &vd);
    g_nic_dev = dev;

    if (vd == 0x813910ec) { // Vendor:Device (Realtek 8139)
        g_nic_iobase = regs[0] & 0xfff8;

        __printf(szout, "Found RTL8139, IO Base: 0x%x, dev: 0x%x\r\n", g_nic_iobase, g_nic_dev);

        GetNicMac();
        __printf(szout, "RTL8139 MAC: %x-%x-%x-%x-%x-%x\r\n",
            gMac[0], gMac[1], gMac[2], gMac[3], gMac[4], gMac[5]);

        rtl8139_init(g_nic_iobase);
    }
    return 0;
}