#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "../utils.h"
#include "../malloc.h"
#include "../pci.h"

// 假设内核中有该函数，或者需要你提供一个虚拟地址到物理地址的转换宏/函数
uint64_t virt_to_phys(void* va) {
	return (uint64_t)va;
}

/* ================= 端口 I/O 原语 ================= */
extern unsigned int  inportbs(unsigned short port);
extern unsigned int  inportb(unsigned short port);
extern unsigned int  inportw(unsigned short port);
extern unsigned int  inportd(unsigned int   port);

extern void outportb(unsigned short port, unsigned char  value);
extern void outportw(unsigned short port, unsigned short value);
extern void outportd(unsigned short port, unsigned int   value);

/* ================= 内存分配与屏障 ================= */
void free_dma_pages(void* buf, int size) {
	__kFree((unsigned long)buf);
}

void* alloc_dma_pages(int size) {
	void* p = (void*)__kMalloc(size);
	if (p) {
		for (int i = 0; i < size; i++) ((uint8_t*)p)[i] = 0;
	}
	return p;
}

void wmb(void) {  }
void rmb(void) {  }

/* ================= Virtio Legacy PCI I/O 寄存器偏移 ================= */
#define VIRTIO_PCI_HOST_FEATURES   0x00
#define VIRTIO_PCI_GUEST_FEATURES  0x04
#define VIRTIO_PCI_QUEUE_PFN       0x08
#define VIRTIO_PCI_QUEUE_NUM       0x0C
#define VIRTIO_PCI_QUEUE_SEL       0x0E
#define VIRTIO_PCI_QUEUE_NOTIFY    0x10
#define VIRTIO_PCI_STATUS          0x12
#define VIRTIO_PCI_ISR             0x13
#define VIRTIO_PCI_CONFIG          0x14

/* 状态位 */
#define VIRTIO_STATUS_ACKNOWLEDGE 1
#define VIRTIO_STATUS_DRIVER      2
#define VIRTIO_STATUS_DRIVER_OK   4
#define VIRTIO_STATUS_FEATURES_OK 8

/* 网络设备特性位 */
#define VIRTIO_NET_F_MAC        (1u << 5)
#define VIRTIO_NET_F_MRG_RXBUF  (1u << 15)

/* 描述符标志 */
#define VIRTQ_DESC_F_NEXT  1
#define VIRTQ_DESC_F_WRITE 2

/* ================= Virtqueue 数据结构 ================= */
#pragma pack(push, 1)

struct virtq_desc {
	uint64_t addr;
	uint32_t len;
	uint16_t flags;
	uint16_t next;
};

struct virtq_avail {
	uint16_t flags;
	uint16_t idx;
	uint16_t ring[1];
};

struct virtq_used_elem {
	uint32_t id;
	uint32_t len;
};

struct virtq_used {
	uint16_t flags;
	uint16_t idx;
	struct virtq_used_elem ring[1];
};

#pragma pack(pop)

struct virtqueue {
	uint16_t size;
	struct virtq_desc* desc;
	struct virtq_avail* avail;
	struct virtq_used* used;
	uint16_t last_used_idx;
	uint16_t free_head;
	uint16_t num_free;
	void** rx_buffers;
	void* alloc_mem;
	size_t  alloc_size;
};

/* ================= 设备全局状态 ================= */
#define VIRTIO_NET_RX_QUEUE 0
#define VIRTIO_NET_TX_QUEUE 1
#define VIRTIO_NET_RX_BUFS  64
#define VIRTIO_NET_BUF_SIZE 1526

struct virtio_net_dev {
	uint16_t  io_base;
	uint64_t  negotiated;
	uint8_t   mac[6];
	struct virtqueue rx_vq;
	struct virtqueue tx_vq;
};

static struct virtio_net_dev g_net;

/* ================= 工具函数 ================= */
static bool is_pow2(uint32_t x) { return x && !(x & (x - 1)); }

static uint8_t vp_read8(uint16_t io, uint16_t off) {
	return (uint8_t)inportb((unsigned short)(io + off));
}
static uint16_t vp_read16(uint16_t io, uint16_t off) {
	return (uint16_t)inportw((unsigned short)(io + off));
}
static uint32_t vp_read32(uint16_t io, uint16_t off) {
	return inportd((unsigned int)(io + off));
}
static void vp_write8(uint16_t io, uint16_t off, uint8_t v) {
	outportb((unsigned short)(io + off), v);
}
static void vp_write16(uint16_t io, uint16_t off, uint16_t v) {
	outportw((unsigned short)(io + off), v);
}
static void vp_write32(uint16_t io, uint16_t off, uint32_t v) {
	outportd((unsigned short)(io + off), v);
}

/* ================= 队列配置 ================= */

static void free_vq(struct virtqueue* vq)
{
	if (vq->rx_buffers) {
		for (uint16_t i = 0; i < vq->size; i++) {
			if (vq->rx_buffers[i]) {
				free_dma_pages(vq->rx_buffers[i], VIRTIO_NET_BUF_SIZE);
			}
		}
		free_dma_pages(vq->rx_buffers, sizeof(void*) * vq->size);
		vq->rx_buffers = NULL;
	}
	if (vq->alloc_mem) {
		free_dma_pages(vq->alloc_mem, vq->alloc_size);
	}
	vq->desc = NULL;
	vq->avail = NULL;
	vq->used = NULL;
	vq->alloc_mem = NULL;
}

static bool setup_vq(struct virtio_net_dev* dev, uint16_t sel, struct virtqueue* vq)
{
	char szout[256];
	uint16_t io = dev->io_base;

	vp_write16(io, VIRTIO_PCI_QUEUE_SEL, sel);
	uint16_t max = vp_read16(io, VIRTIO_PCI_QUEUE_NUM);

	__printf(szout, "Virtio VQ: sel=%d, num=%d\r\n", sel, max);

	if (max == 0) {
		__printf(szout, "Virtio VQ: max queue num is 0\r\n");
		return false;
	}
	if (!is_pow2(max)) {
		__printf(szout, "Virtio VQ: max queue num not pow2\r\n");
		return false;
	}

	uint16_t size = (max > 256) ? 256 : max;
	vq->size = size;

	size_t desc_sz = (size_t)size * sizeof(struct virtq_desc);
	size_t avail_sz = sizeof(struct virtq_avail) + (size_t)size * sizeof(uint16_t) + 2;
	size_t used_sz = sizeof(struct virtq_used) + (size_t)size * sizeof(struct virtq_used_elem) + 2;

	size_t total = desc_sz + avail_sz + used_sz + 4096;

	void* mem = alloc_dma_pages(total);
	if (!mem) {
		__printf(szout, "Virtio VQ: alloc_dma_pages failed\r\n");
		return false;
	}

	vq->alloc_mem = mem;
	vq->alloc_size = total;

	size_t pa = (size_t)virt_to_phys(mem);
	pa = (pa + 4095) & ~((size_t)4095);
	uint8_t* p = (uint8_t*)((char*)mem + (pa - (size_t)virt_to_phys(mem)));

	vq->desc = (struct virtq_desc*)p;
	p += desc_sz;

	size_t ap = (size_t)p;
	ap = (ap + 1) & ~((size_t)1);
	vq->avail = (struct virtq_avail*)ap;
	p = (uint8_t*)ap + avail_sz;

	size_t up = (size_t)p;
	up = (up + 3) & ~((size_t)3);
	vq->used = (struct virtq_used*)up;

	vp_write32(io, VIRTIO_PCI_QUEUE_PFN, (uint32_t)(pa >> 12));
	__printf(szout, "Virtio VQ: PFN = 0x%x\r\n", (uint32_t)(pa >> 12));

	vq->last_used_idx = 0;
	vq->free_head = 0;
	vq->num_free = size;
	return true;
}

static bool fill_rx_queue(struct virtio_net_dev* dev, uint16_t num)
{
	struct virtqueue* vq = &dev->rx_vq;
	if (num > vq->size) num = vq->size;

	vq->rx_buffers = (void**)alloc_dma_pages(sizeof(void*) * vq->size);
	if (!vq->rx_buffers) return false;

	for (uint16_t i = 0; i < num; i++) {
		void* buf = alloc_dma_pages(VIRTIO_NET_BUF_SIZE);
		if (!buf) return false;
		vq->rx_buffers[i] = buf;

		vq->desc[i].addr = (uint64_t)(size_t)virt_to_phys(buf);
		vq->desc[i].len = VIRTIO_NET_BUF_SIZE;
		vq->desc[i].flags = VIRTQ_DESC_F_WRITE;
		vq->desc[i].next = 0;

		vq->avail->ring[i] = i;
	}

	wmb();
	vq->avail->idx = num;
	wmb();

	vp_write16(dev->io_base, VIRTIO_PCI_QUEUE_NOTIFY, VIRTIO_NET_RX_QUEUE);
	return true;
}

/* ================= 初始化入口 ================= */
bool virtio_net_init()
{
	DWORD reg[4];
	DWORD cls = 0;
	DWORD vd = 0;
	char szout[256];

	getNetcard(reg, &cls, &vd);
	EnablePciInt(cls);

	int pinint = getPciDevInt(cls);

	__printf(szout, "Virtio Init: class=%x vender=%x bar=%x int=%x\r\n", cls, vd, reg[0], pinint);

	if ((vd & 0xffff) != 0x1AF4) {
		__printf(szout, "Virtio Error: Not Virtio Device\r\n");
		return false;
	}

	if (!(reg[0] & 1)) {
		__printf(szout, "Virtio Error: BAR0 is not IO BAR\r\n");
		return false;
	}

	uint16_t io_base = (uint16_t)(reg[0] & 0xFFFC);
	struct virtio_net_dev* dev = &g_net;
	dev->io_base = io_base;

	__printf(szout, "Virtio Init: IO base = 0x%x\r\n", io_base);

	// 1. 复位设备
	vp_write8(io_base, VIRTIO_PCI_STATUS, 0);
	// 延时不卡死循环
	for (volatile int i = 0; i < 100000; i++);

	uint8_t st = vp_read8(io_base, VIRTIO_PCI_STATUS);
	__printf(szout, "Virtio Init: Reset Done. Status = 0x%x\r\n", st);
	if (st == 0xFF) {
		__printf(szout, "Virtio Error: IO port reads 0xFF! Bus dead.\r\n");
		return 0;
	}

	// 2. 设置 ACKNOWLEDGE 和 DRIVER 状态
	vp_write8(io_base, VIRTIO_PCI_STATUS, VIRTIO_STATUS_ACKNOWLEDGE);
	vp_write8(io_base, VIRTIO_PCI_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);
	st = vp_read8(io_base, VIRTIO_PCI_STATUS);
	__printf(szout, "Virtio Init: ACK + DRIVER sent. Status = 0x%x\r\n", st);

	// 3. 协商特性
	uint32_t dev_features = vp_read32(io_base, VIRTIO_PCI_HOST_FEATURES);
	__printf(szout, "Virtio Init: Host Features = 0x%x\r\n", dev_features);

	uint32_t want = dev_features & (VIRTIO_NET_F_MAC | VIRTIO_NET_F_MRG_RXBUF);
	vp_write32(io_base, VIRTIO_PCI_GUEST_FEATURES, want);
	dev->negotiated = want;
	__printf(szout, "Virtio Init: Guest Features = 0x%x\r\n", want);

	vp_write8(io_base, VIRTIO_PCI_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK);
	st = vp_read8(io_base, VIRTIO_PCI_STATUS);
	__printf(szout, "Virtio Init: FEATURES_OK sent. Status = 0x%x\r\n", st);

	if (!(st & VIRTIO_STATUS_FEATURES_OK)) {
		__printf(szout, "Virtio Error: FEATURES_OK not accepted!\r\n");
		return false;
	}

	// 4. 读取 MAC 地址
	if (want & VIRTIO_NET_F_MAC) {
		for (int i = 0; i < 6; i++)
			dev->mac[i] = vp_read8(io_base, VIRTIO_PCI_CONFIG + i);
		__printf(szout, "Virtio Init: MAC = %x:%x:%x:%x:%x:%x\r\n", dev->mac[0], dev->mac[1], dev->mac[2], dev->mac[3], dev->mac[4], dev->mac[5]);
	}

	// 5. 初始化队列
	if (!setup_vq(dev, VIRTIO_NET_RX_QUEUE, &dev->rx_vq)) {
		__printf(szout, "Virtio Error: RX VQ setup failed!\r\n");
		return false;
	}

	if (!setup_vq(dev, VIRTIO_NET_TX_QUEUE, &dev->tx_vq)) {
		__printf(szout, "Virtio Error: TX VQ setup failed!\r\n");
		free_vq(&dev->rx_vq);
		return false;
	}

	// 6. 填充 RX 队列
	if (!fill_rx_queue(dev, VIRTIO_NET_RX_BUFS)) {
		__printf(szout, "Virtio Error: Fill RX queue failed!\r\n");
		free_vq(&dev->rx_vq); free_vq(&dev->tx_vq);
		return false;
	}

	// 7. 通知设备驱动就绪
	vp_write8(io_base, VIRTIO_PCI_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK | VIRTIO_STATUS_DRIVER_OK);
	__printf(szout, "Virtio Init: Driver OK! Init complete!\r\n");

	while (0) {
		// 1. 必须读取 ISR 寄存器！这个动作会清除设备的中断标志
		uint8_t isr = vp_read8(io_base, 0x13);

		// 2. 检查 Bit 0 (队列中断)
		if (isr & 0x01) {
			__printf(szout, "Virtio int!\r\n");
			// 有队列事件，去处理 rx_vq 的 used 环
			// 比如检查 vq->last_used_idx != vq->used->idx
		}

		// 3. 发送 EOI 给 8259
		// outportb(0x20, 0x20); // 主片
	}
	
	//__sleep_delay(-1);
	return true;
}