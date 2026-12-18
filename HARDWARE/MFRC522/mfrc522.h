#ifndef __MFRC522_H
#define __MFRC522_H

#include "sys.h"

/* ================== 硬件连接 (STM32F407ZET6) ==================
 *  MFRC522 模块          STM32
 *  ---------------------------------------------
 *  SCK   (SPI3_SCK)  ->  PB3   (AF6)
 *  MISO  (SPI3_MISO) ->  PB4   (AF6)
 *  MOSI  (SPI3_MOSI) ->  PB5   (AF6)
 *  SDA/NSS (片选)    ->  PG7
 *  RST   (复位)      ->  PG8
 *  -------------------------------------------------------------
 *  说明: PB3/PB4 上电默认是 JTAG 的 JTDO/NJTRST 功能(AF0),
 *        本驱动把它们重新映射成 SPI3(AF6), SWD 下载(PA13/PA14)不受影响。
 *        如实际模块的 CS/RST 接反, 只需交换下面 CS 与 RST 两组宏。
 * ============================================================== */
#define MFRC522_CS_SET()    GPIO_SetBits(GPIOG, GPIO_Pin_7)
#define MFRC522_CS_CLR()    GPIO_ResetBits(GPIOG, GPIO_Pin_7)
#define MFRC522_RST_SET()   GPIO_SetBits(GPIOG, GPIO_Pin_8)
#define MFRC522_RST_CLR()   GPIO_ResetBits(GPIOG, GPIO_Pin_8)

/////////////////////////////////////////////////////////////////////
// MF522 命令字
/////////////////////////////////////////////////////////////////////
#define PCD_IDLE              0x00               // 取消当前命令
#define PCD_AUTHENT           0x0E               // 验证密钥
#define PCD_RECEIVE           0x08               // 接收数据
#define PCD_TRANSMIT          0x04               // 发送数据
#define PCD_TRANSCEIVE        0x0C               // 发送并接收数据
#define PCD_RESETPHASE        0x0F               // 复位
#define PCD_CALCCRC           0x03               // CRC 计算

/////////////////////////////////////////////////////////////////////
// Mifare_One 卡片命令字
/////////////////////////////////////////////////////////////////////
#define PICC_REQIDL           0x26               // 寻天线区内未进入休眠状态的卡
#define PICC_REQALL           0x52               // 寻天线区内全部卡(含休眠卡)
#define PICC_ANTICOLL1        0x93               // 防冲撞
#define PICC_ANTICOLL2        0x95
#define PICC_AUTHENT1A        0x60               // 验证 A 密钥
#define PICC_AUTHENT1B        0x61
#define PICC_READ             0x30               // 读块
#define PICC_WRITE            0xA0               // 写块
#define PICC_DECREMENT        0xC0
#define PICC_INCREMENT        0xC1
#define PICC_RESTORE          0xC2
#define PICC_TRANSFER         0xB0
#define PICC_HALT             0x50               // 休眠

/////////////////////////////////////////////////////////////////////
// MF522 寄存器定义
/////////////////////////////////////////////////////////////////////
// PAGE 0
#define CommandReg            0x01
#define ComIEnReg             0x02
#define DivlEnReg             0x03
#define ComIrqReg             0x04
#define DivIrqReg             0x05
#define ErrorReg              0x06
#define Status1Reg            0x07
#define Status2Reg            0x08
#define FIFODataReg           0x09
#define FIFOLevelReg          0x0A
#define WaterLevelReg         0x0B
#define ControlReg            0x0C
#define BitFramingReg         0x0D
#define CollReg               0x0E
// PAGE 1
#define ModeReg               0x11
#define TxModeReg             0x12
#define RxModeReg             0x13
#define TxControlReg          0x14
#define TxAutoReg             0x15
#define RxSelReg              0x17
#define RFCfgReg              0x26
// PAGE 2
#define CRCResultRegH         0x21
#define CRCResultRegL         0x22
#define ModWidthReg            0x24
#define TModeReg              0x2A
#define TPrescalerReg         0x2B
#define TReloadRegH           0x2C
#define TReloadRegL           0x2D
// PAGE 3
#define VersionReg            0x37

/////////////////////////////////////////////////////////////////////
// 返回值
/////////////////////////////////////////////////////////////////////
#define MI_OK                 0
#define MI_NOTAGERR           1
#define MI_ERR                2

#define MAX_LEN               18

/////////////////////////////////////////////////////////////////////
// 供调试观察的全局变量(可在 J-Link 中直接查看 RAM)
/////////////////////////////////////////////////////////////////////
extern volatile u8  g_mfrc522_version;   // VersionReg, 0x91/0x92 为正品, 0x00 说明 SPI 不通
extern volatile u8  g_card_uid[4];       // 最近一次读到的 4 字节卡号
extern volatile u32 g_card_count;        // 读卡成功次数
extern volatile u8  g_card_status;       // 最近一次读卡结果 MI_OK/MI_ERR
extern volatile u8  g_mfrc522_dbg[8];    // 自检用: dbg[0]=版本, [1]=寻卡, [2]=防冲撞, [3]=选卡位数, [4]=ErrorReg, [5]=重初始化次数, [6]=寻卡成功次数, [7]=ComIrqReg

/////////////////////////////////////////////////////////////////////
// 函数声明
/////////////////////////////////////////////////////////////////////
void MFRC522_SPI3_Init(void);
void Write_MFRC522(u8 addr, u8 val);
u8   Read_MFRC522(u8 addr);
void SetBitMask(u8 reg, u8 mask);
void ClearBitMask(u8 reg, u8 mask);
void AntennaOn(void);
void AntennaOff(void);
void MFRC522_Reset(void);
u8   MFRC522_Init(void);                 // 返回 VersionReg 的值
u8   MFRC522_ReadVersion(void);
u8   MFRC522_ToCard(u8 command, u8 *sendData, u8 sendLen, u8 *backData, u16 *backLen);
u8   MFRC522_Request(u8 reqMode, u8 *TagType);
u8   MFRC522_Anticoll(u8 *serNum);
void CalulateCRC(u8 *pIndata, u8 len, u8 *pOutData);
u8   MFRC522_SelectTag(u8 *serNum);
u8   MFRC522_Auth(u8 authMode, u8 BlockAddr, u8 *Sectorkey, u8 *serNum);
u8   MFRC522_Read(u8 blockAddr, u8 *recvData);
u8   MFRC522_Write(u8 blockAddr, u8 *writeData);
void MFRC522_Halt(void);
u8   MFRC522_ReadCard(u8 *uid, u8 *atqa); // 完整读卡流程: 寻卡+防冲撞+选卡
u8   MFRC522_PollCard(u8 *uid, u8 *atqa); /* fast idle poll: single REQA, short timer, no retry */

#endif
