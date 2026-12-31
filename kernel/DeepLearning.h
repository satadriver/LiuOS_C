#pragma once

#include "def.h"
#include "kann-master/kann.h"

#define		TASK_DISPATCH_SAMPLE		(0x400)

#define		ML_TASK_LIMIT				32

#define		TASK_DISPATCH_ERROR_RATE	(10.0)

#define		SLIDE_SIZE					4

//#define		RNN_NO_PADDING

#ifdef RNN_NO_PADDING
#define		TASK_STEP_BYTES				(g_rnn_task_count * sizeof(TaskSwitchSample) + sizeof(int))
#else
#define		TASK_STEP_BYTES				sizeof(TaskPredictParam)
#endif

#pragma pack(1)

struct TaskSwitchSample {
	float tickrate;
	float cpurate;
	float mem;
	float alloc;
	float user;
	float window;
	float delta;
	float priority;
	float authority;
	float sleep;
	float delay;
};

#ifdef  RNN_NO_PADDING
struct TaskPredictParam {
	TaskSwitchSample task[ML_TASK_LIMIT];
	int result;
};
#else
struct TaskPredictParam {
	TaskSwitchSample task[ML_TASK_LIMIT];
	int result;
	int realN;
};
#endif

typedef struct {
	int n_in;
	int ulen;
	int n;
	float* x;      // 输入：n_samples × T × N × 11 个 float
	float* y;      // 标签：n_samples × N 个 float
	int realN;
} bit_data_t;



/* ---------- 预测窗口 ---------- */
typedef struct {
	int n_steps;                          /* 有效步数，<= SLIDE_SIZE */
	TaskPredictParam steps[SLIDE_SIZE];   /* 按时间顺序，steps[n_steps-1] 为最新 */
} TaskPredictWindow;

#pragma pack()



int IsTrainingComplete();

int CollectRNNSample(TaskPredictParam* tp,int);

#ifdef DLL_EXPORT

extern "C" __declspec(dllexport) int g_rnn_sample_cpu;

extern "C" __declspec(dllexport) int g_rnn_task_count;

extern "C" __declspec(dllexport)int g_tasks_cpu_array[256];
extern "C" __declspec(dllexport) int g_dl_task_total;
extern "C" __declspec(dllexport) int g_td_mix_enable;

extern "C" __declspec(dllexport) int g_dl_lock;

extern "C" __declspec(dllexport) TaskPredictParam * g_dl_data;

extern "C" __declspec(dllexport) int g_dl_train_complete;

extern "C" __declspec(dllexport) int g_dl_data_cnt;

extern "C" __declspec(dllexport) double g_dl_rate;

extern "C" __declspec(dllexport) kann_t* g_dl_ann ;

extern "C" __declspec(dllexport) int CollectDlSample(TaskPredictParam*,int);

extern "C" __declspec(dllexport) int TaskSchedulePredictMLP(TaskPredictParam* tp);

extern "C" __declspec(dllexport) int TaskSchedulePredictRNN(TaskPredictParam* tp);

extern "C" __declspec(dllexport) int TaskSchedulePredictRNNInit(void);

#else
extern "C" __declspec(dllimport) int g_rnn_sample_cpu;

extern "C" __declspec(dllimport) int g_rnn_task_count;

extern "C" __declspec(dllimport) int g_tasks_cpu_array[256];
extern "C" __declspec(dllimport) int g_dl_task_total;
extern "C" __declspec(dllimport) int g_td_mix_enable;

extern "C" __declspec(dllimport) int g_dl_lock;

extern "C" __declspec(dllimport) TaskPredictParam * g_dl_data;

extern "C" __declspec(dllimport) int g_dl_train_complete;

extern "C" __declspec(dllimport) int g_dl_data_cnt;

extern "C" __declspec(dllimport) double g_dl_rate;

extern "C" __declspec(dllimport) kann_t * g_dl_ann;

extern "C" __declspec(dllimport) int CollectDlSample(TaskPredictParam*,int);

extern "C" __declspec(dllimport) int TaskSchedulePredictMLP(TaskPredictParam* tp);

extern "C" __declspec(dllimport) int TaskSchedulePredictRNN(TaskPredictParam* tp);

extern "C" __declspec(dllimport) int TaskSchedulePredictRNNInit(void);
#endif
