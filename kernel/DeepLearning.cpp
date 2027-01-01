
#include "DeepLearning.h"
#include "kann-master/kann.h"
#include "apic.h"
#include "video.h"

#ifdef _DEBUG
#include "process.h"
#include "math.h"
#include "systemService.h"
#include "task.h"
#include "Pe.h"
#include "Thread.h"

#include "libc.h"
#include "malloc.h"
#else
#include "math.h"
#include "systemService.h"
#include "task.h"
#include "Pe.h"
#include "Thread.h"
#include "process.h"
#include "taskPriority.h"
#include "libc.h"
#include "malloc.h"

#endif



#define sqrt __sqrt
#define sqrtf __sqrtf
#define exp __exp
#define expf __expf
#define log __log
#define sin __sin
#define cos __cos
#define sinf __sinf
#define cosf __cosf
#define fabs __fabs
#define fabsf __fabsf
#define logf __logf


#define malloc my_malloc
#define free my_free
#define realloc my_realloc
#define calloc my_calloc

#define memcpy my_memcpy
#define memset	my_memset

#define abort my_abort

#define printf my_printf
#define fprintf my_fprintf

#define fread my_fread
#define fopen my_fopen
#define fwrite my_fwrite
#define fclose my_fclose
#define strcmp my_strcmp
#define strcat my_strcat
#define strlen my_strlen
#define strcpy my_strcpy
#define strncmp my_strncmp

#define wcslen my_wcslen
#define wcscmp my_wcscmp
#define wcscat my_wcscat
#define wcsstr my_wcsstr
#define wcscpy my_wcscpy

#define fputc my_fputc
#define fgetc my_fgetc
#define fgets my_fgets
#define fputs my_fputs


// to compile and run: gcc -O2 this-prog.c kann.c kautodiff.c -lm && ./a.out

int g_rnn_task_count = 0;
int g_rnn_sample_cpu = 0;

int g_td_mix_enable = 0;

int g_dl_lock = 0;

int g_dl_train_complete = 0;

TaskPredictParam* g_dl_data = 0;

int g_dl_data_cnt = 0;

kann_t* g_dl_ann = 0;

double g_dl_rate = 100.0;

int g_dl_task_total = 0;



int CollectDlSample(TaskPredictParam * tp,int count)
{
	if (g_dl_task_total < ML_TASK_LIMIT)
		return 0;

	__enterSpinlock(&g_dl_lock);

	if (g_dl_data != 0 && g_dl_data_cnt < TASK_DISPATCH_SAMPLE) {
		__memcpy((char*)&g_dl_data[g_dl_data_cnt], (char*)tp,sizeof(TaskPredictParam));
		g_dl_data_cnt++;
	}

	__leaveSpinlock(&g_dl_lock);

	//printf("%s %d g_dl_data_cnt:%d\r\n", __FUNCTION__, __LINE__, g_dl_data_cnt);

	DWORD pos = (gVideoHeight - GRAPHCHAR_HEIGHT * 2) * gVideoWidth * gBytesPerPixel + (gVideoWidth / 2) * gBytesPerPixel;

	char szout[256];
	__sprintf(szout, (char*)"ml training packet total:%x ", g_dl_data_cnt);
	__drawGraphChar((char*)szout, 0, pos, TASKBARCOLOR);

	int seq = __krdtsc() % count;
	seq = tp->result;

	pos = (gVideoHeight - GRAPHCHAR_HEIGHT * 3) * gVideoWidth * gBytesPerPixel;
	__sprintf(szout, (char*)"alloc:%lf,mem:%lf,auth:%lf,delta:%lf,priority:%lf,cpu:%lf,rate:%lf,sleep:%lf,user:%lf,window:%lf,delay:%lf                ", 
		tp->task[seq].alloc, tp->task[seq].mem, tp->task[seq].authority, tp->task[seq].delta,tp->task[seq].priority,
		tp->task[seq].cpurate, tp->task[seq].tickrate,tp->task[seq].sleep, tp->task[seq].user, tp->task[seq].window,
		tp->task[seq].delay);
	__drawGraphChar((char*)szout, 0, pos, TASKBARCOLOR);
	return g_dl_data_cnt;
}

int IsTrainingComplete() {
	if (g_dl_train_complete == 0 || g_dl_rate >= TASK_DISPATCH_ERROR_RATE) {
		return 0;
	}
	return 1;
}


int TaskSchedulePredictMLP(TaskPredictParam* tp) {

	//printf("%s %d entry\r\n", __FUNCTION__, __LINE__);
	
	unsigned long long tick1 = __krdtsc();

	if (g_dl_train_complete == 0 || g_dl_rate >= TASK_DISPATCH_ERROR_RATE) {
		return -1;
	}
	int outSize = ML_TASK_LIMIT;
	int realN = tp->realN;
	if (realN <= 0 || realN > outSize) realN = outSize;
	
	__enterSpinlock(&g_dl_lock);

	const float* y1 = kann_apply1(g_dl_ann, (float*)tp);

	float max = -1e30f;		//why not be -1?
	int num = -1;
	for (int j = 0; j < realN; j++) {
		if (y1[j] > max) {
			max = y1[j];
			num = j;
		}
	}
	unsigned long long tick2 = __krdtsc();
	g_task_reason_cost = (g_task_reason_cost + tick2 - tick1) / 2;

	__leaveSpinlock(&g_dl_lock);

	//printf("%s %d entry\r\n", __FUNCTION__, __LINE__);
	return num;
}


/* ================= 全局推理状态 ================= */
static kann_t* g_dl_infer = 0;        /* 推理专用 unroll 图，batch = N */
static int     g_dl_infer_out = -1;   /* 输出节点（cost 前的 softmax）索引 */

static float* g_infer_xbuf[SLIDE_SIZE] = { 0 };
static int    g_infer_xbuf_n = 0;    /* 当前 xbuf 按 N 分配 */





int TaskSchedulePredictRNNInit(void)
{
	if (!g_dl_ann) return -1;
	if (g_dl_infer) { kann_delete(g_dl_infer); g_dl_infer = 0; }
#ifdef  RNN_NO_PADDING
	int N = g_rnn_task_count;
#else
	int N = ML_TASK_LIMIT;
#endif
	if (N <= 0 || N > ML_TASK_LIMIT) return -1;

	g_dl_infer = kann_unroll(g_dl_ann, SLIDE_SIZE);
	if (!g_dl_infer) return -1;

	/* 推理 batch = N：每个时间步喂 N 个任务特征，输出 N×2 概率 */
	kann_set_batch_size(g_dl_infer, N);
	kann_switch(g_dl_infer, 0);

	/* 1) 优先找 ext_label == 1 的输出层（训练建图时已标记） */
	g_dl_infer_out = -1;
	for (int i = 0; i < g_dl_infer->n; ++i) {
		if (g_dl_infer->v[i] && g_dl_infer->v[i]->ext_label == 1) {
			g_dl_infer_out = i;
			break;
		}
	}

	/* 2) 兜底：KANN_F_OUT */
	if (g_dl_infer_out < 0) {
		g_dl_infer_out = kann_find(g_dl_infer, KANN_F_OUT, 0);
		if (g_dl_infer_out < 0) g_dl_infer_out = kann_find(g_dl_infer, KANN_F_OUT, -1);
	}

	if (g_dl_infer_out < 0) {
		printf("FATAL: infer output node not found\n");
		kann_delete(g_dl_infer);
		g_dl_infer = 0;
		return -1;
	}

	kad_node_t* on = g_dl_infer->v[g_dl_infer_out];
	printf("INFER INIT: N=%d ulen=%d out_idx=%d n_nodes=%d n_d=%d d0=%d d1=%d d2=%d\n",
		N, SLIDE_SIZE, g_dl_infer_out, g_dl_infer->n,
		on ? on->n_d : -1,
		(on && on->n_d > 0) ? on->d[0] : -1,
		(on && on->n_d > 1) ? on->d[1] : -1,
		(on && on->n_d > 2) ? on->d[2] : -1);

	/* 预分配输入缓冲：每步 N * inSize 个 float */
	
	if (g_infer_xbuf_n != N) {
		const int inSize = (int)(sizeof(TaskSwitchSample) / sizeof(float));
		for (int k = 0; k < SLIDE_SIZE; ++k) {
			if (g_infer_xbuf[k]) { free(g_infer_xbuf[k]); g_infer_xbuf[k] = 0; }
			g_infer_xbuf[k] = (float*)calloc((size_t)N * inSize, sizeof(float));
			if (!g_infer_xbuf[k]) {
				printf("FATAL: infer xbuf alloc fail at k=%d\n", k);
				return -1;
			}
		}
		g_infer_xbuf_n = N;
	}

	return 0;
}



int TaskSchedulePredictWindow(const TaskPredictWindow* win)
{
	if (g_dl_train_complete == 0 || g_dl_infer == 0) return -1;
	if (win == 0 || win->n_steps <= 0 || win->n_steps > SLIDE_SIZE) return -1;

#ifdef RNN_NO_PADDING
	int N = g_rnn_task_count;
#else
	int N = ML_TASK_LIMIT;
#endif
	if (N <= 0 || N > ML_TASK_LIMIT) return -1;
	if (g_infer_xbuf_n != N) return -1;
	if (g_dl_infer_out < 0) return -1;

	const int inSize = (int)(sizeof(TaskSwitchSample) / sizeof(float));
	const int ulen = SLIDE_SIZE;

	/* 最新一步真实任务数，用于最终 argmax */
#ifdef RNN_NO_PADDING
	int realN = N;
#else
	int realN = win->steps[win->n_steps - 1].realN;
#endif
	if (realN <= 0 || realN > N) return -1;

	int offset = ulen - win->n_steps;
	for (int k = 0; k < ulen; ++k) {
		int src = k - offset;
		if (src < 0) src = 0;
		if (src >= win->n_steps) src = win->n_steps - 1;

		/* 该时间步自己的真实任务数 */
#ifdef RNN_NO_PADDING
		int step_realN = N;
#else
		int step_realN = win->steps[src].realN;
		if (step_realN <= 0 || step_realN > N) step_realN = N;
#endif

		float* dst = g_infer_xbuf[k];
		if (!dst) return -1;

		for (int n = 0; n < N; ++n) {
			if (n < step_realN) {
				memcpy(&dst[n * inSize],&win->steps[src].task[n],sizeof(TaskSwitchSample));
			}
			else {
				memset(&dst[n * inSize], 0, inSize * sizeof(float));
			}
		}
	}

	int num = -1;
	float best = -1e30f;

	__enterSpinlock(&g_dl_lock);

	kann_feed_bind(g_dl_infer, KANN_F_IN, 0, g_infer_xbuf);
	kad_eval_at(g_dl_infer->n, g_dl_infer->v, g_dl_infer_out);

	const float* prob = g_dl_infer->v[g_dl_infer_out]->x;
	kad_node_t* on = g_dl_infer->v[g_dl_infer_out];
	if (prob) {
		static int dbg_once = 0;
		if (!dbg_once) {
			dbg_once = 1;
			printf("prob[0..7]=%.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f\n",
				prob[0], prob[1], prob[2], prob[3],prob[4], prob[5], prob[6], prob[7]);
			printf("out_idx=%d n_d=%d d0=%d d1=%d d2=%d\n",
				g_dl_infer_out, on->n_d,
				on->n_d > 0 ? on->d[0] : -1,
				on->n_d > 1 ? on->d[1] : -1,
				on->n_d > 2 ? on->d[2] : -1);
		}

		/* 确认输出布局后固定：
		 * 若 [N][2]：base = prob
		 * 若 [ulen][N][2]：base = prob + (ulen-1)*N*2
		 */
		const float* base = prob;

		for (int n = 0; n < realN; ++n) {
			float score = base[n * 2 + 1] - base[n * 2];
			if (score > best) { best = score; num = n; }
		}
	}

	__leaveSpinlock(&g_dl_lock);
	return (num >= 0) ? num : -1;
}


/* 单点封装：历史窗口维护 + 预测 */
static TaskPredictParam g_hist[SLIDE_SIZE];
static int g_hist_cnt = 0;

int TaskSchedulePredictRNN(TaskPredictParam* tp)
{
	if (!tp) return -1;

	unsigned long long tick1 = __krdtsc();

	__enterSpinlock(&g_dl_lock);
	if (g_hist_cnt < SLIDE_SIZE) {
		g_hist[g_hist_cnt++] = *tp;
	}
	else {
		__memmove((char*)&g_hist[0], (char*)&g_hist[1],sizeof(TaskPredictParam) * (SLIDE_SIZE - 1));
		g_hist[SLIDE_SIZE - 1] = *tp;
	}
	TaskPredictWindow win;
	win.n_steps = g_hist_cnt;
	memcpy(win.steps, g_hist, sizeof(TaskPredictParam) * g_hist_cnt);

	__leaveSpinlock(&g_dl_lock);

	int seq = TaskSchedulePredictWindow(&win);

	unsigned long long tick2 = __krdtsc();
	g_task_reason_cost = (g_task_reason_cost + tick2 - tick1) / 2;

	return seq;
}

#ifdef  RNN_NO_PADDING
int CollectRNNSample(TaskPredictParam* tp, int count)
{
	if (g_dl_task_total < ML_TASK_LIMIT)
		return 0;

	int id = *(DWORD*)(LOCAL_APIC_BASE + 0x20) >> 24;
	if (g_rnn_sample_cpu != id) {
		return 0;
	}
	__enterSpinlock(&g_dl_lock);

	if (g_dl_data != 0 && g_dl_data_cnt < TASK_DISPATCH_SAMPLE) {

		// 每个时间步的大小 = g_rnn_task_count 个 TaskSwitchSample + 1 个 int
		int size = g_rnn_task_count * sizeof(TaskSwitchSample) + sizeof(float);

		// 定位到第 g_dl_data_cnt 个时间步
		char* buf = (char*)g_dl_data + g_dl_data_cnt * size;

		// 拷贝 g_rnn_task_count 个 TaskSwitchSample
		__memcpy(buf, (char*)tp->task, g_rnn_task_count * sizeof(TaskSwitchSample));

		// 拷贝 result
		__memcpy(buf + g_rnn_task_count * sizeof(TaskSwitchSample), (char*)&tp->result, sizeof(int));

		// 时间步计数 +1
		g_dl_data_cnt += 1;
	}

	__leaveSpinlock(&g_dl_lock);

	DWORD pos = (gVideoHeight - GRAPHCHAR_HEIGHT * 2) * gVideoWidth * gBytesPerPixel + (gVideoWidth / 2) * gBytesPerPixel;

	char szout[256];
	__sprintf(szout, (char*)"rnn sample total:%x ", g_dl_data_cnt);
	__drawGraphChar((char*)szout, 0, pos, TASKBARCOLOR);

	int seq = __krdtsc() % count;
	seq = tp->result;

	pos = (gVideoHeight - GRAPHCHAR_HEIGHT * 3) * gVideoWidth * gBytesPerPixel;
	__sprintf(szout, (char*)"alloc:%lf,mem:%lf,auth:%lf,delta:%lf,priority:%lf,cpu:%lf,rate:%lf,sleep:%lf,user:%lf,window:%lf,delay:%lf                ",
		tp->task[seq].alloc, tp->task[seq].mem, tp->task[seq].authority, tp->task[seq].delta, tp->task[seq].priority,
		tp->task[seq].cpurate, tp->task[seq].tickrate, tp->task[seq].sleep, tp->task[seq].user, tp->task[seq].window,
		tp->task[seq].delay);
	__drawGraphChar((char*)szout, 0, pos, TASKBARCOLOR);
	return g_dl_data_cnt;
}
#else
int CollectRNNSample(TaskPredictParam* tp, int count)
{
	if (g_dl_task_total < ML_TASK_LIMIT)
		return 0;

	if (tp->realN <= 0 || tp->realN > ML_TASK_LIMIT) return 0;

	int id = *(DWORD*)(LOCAL_APIC_BASE + 0x20) >> 24;

	__enterSpinlock(&g_dl_lock);

	if (g_dl_data != 0 && g_dl_data_cnt < TASK_DISPATCH_SAMPLE) {

		int size = sizeof(TaskPredictParam);

		// 定位到第 g_dl_data_cnt 个时间步
		char* buf = (char*)g_dl_data + g_dl_data_cnt * size;

		// 拷贝 g_rnn_task_count 个 TaskSwitchSample
		__memcpy(buf, (char*)tp, sizeof(TaskPredictParam));

		// 时间步计数 +1
		g_dl_data_cnt += 1;
	}

	__leaveSpinlock(&g_dl_lock);

	DWORD pos = (gVideoHeight - GRAPHCHAR_HEIGHT * 2) * gVideoWidth * gBytesPerPixel + (gVideoWidth / 2) * gBytesPerPixel;

	char szout[256];
	__sprintf(szout, (char*)"rnn sample total:%x ", g_dl_data_cnt);
	__drawGraphChar((char*)szout, 0, pos, TASKBARCOLOR);

	int seq = __krdtsc() % count;
	seq = tp->result;

	pos = (gVideoHeight - GRAPHCHAR_HEIGHT * 3) * gVideoWidth * gBytesPerPixel;
	__sprintf(szout, (char*)"alloc:%lf,mem:%lf,auth:%lf,delta:%lf,priority:%lf,cpu:%lf,rate:%lf,sleep:%lf,user:%lf,window:%lf,delay:%lf                ",
		tp->task[seq].alloc, tp->task[seq].mem, tp->task[seq].authority, tp->task[seq].delta, tp->task[seq].priority,
		tp->task[seq].cpurate, tp->task[seq].tickrate, tp->task[seq].sleep, tp->task[seq].user, tp->task[seq].window,
		tp->task[seq].delay);
	__drawGraphChar((char*)szout, 0, pos, TASKBARCOLOR);
	return g_dl_data_cnt;
}
#endif



