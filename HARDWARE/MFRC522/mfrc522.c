/**
  ******************************************************************************
  * @file    mfrc522.c
  * @brief   MFRC522(RC522) 13.56MHz 读卡驱动
  *          移植自 MFRC522_Pro 例程(STM32F103 + SPI3), 适配 STM32F407ZET6 + 标准外设库
  *
  *  引脚连接:
  *      MFRC522 SCK  -> PB3   (SPI3_SCK,  AF6)
  *      MFRC522 MISO -> PB4   (SPI3_MISO, AF6)
  *      MFRC522 MOSI -> PB5   (SPI3_MOSI, AF6)
  *      MFRC522 SDA  -> PG7   (片选 CS)
  *      MFRC522 RST  -> PG8   (复位)
  *
  *  与参考例程的主要差异:
  *      1) F1 的 GPIO_Mode_AF_PP 改为 F4 的 GPIO_Mode_AF + GPIO_PinAFConfig(AF6);
  *      2) 1us 软件延时改为 sys.c 中基于 SysTick 的 delay_ms;
  *      3) 增加芯片自检(版本号)、寻卡失败时重建射频场等鲁棒性处理。
  ******************************************************************************
  */

#include "mfrc522.h"
#include "delay.h"

/* 调试用全局变量, 可用 J-Link/Keil 直接观察 RAM */
volatile u8  g_mfrc522_version = 0;      /* VersionReg: 0x91/0x92 正品, 0x00 SPI 不通 */
volatile u8  g_card_uid[4]     = {0};    /* 最近一次读到的 4 字节卡号 */
volatile u32 g_card_count      = 0;      /* 读卡成功次数 */
volatile u8  g_card_status     = MI_ERR; /* 最近一次读卡结果 */

volatile u8  g_mfrc522_dbg[8]  = {0};
/*  dbg[0] VersionReg          dbg[1] 最近一次寻卡结果
 *  dbg[2] 最近一次防冲撞结果   dbg[3] 最近一次选卡返回位数
 *  dbg[4] 最近一次 ErrorReg    dbg[5] 芯片重新初始化次数
 *  dbg[6] 寻卡成功累计次数     dbg[7] 最近一次 ComIrqReg                       */

/*------------------------------------------------------------------
 * SPI3 底层
 *----------------------------------------------------------------*/
void MFRC522_SPI3_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;
    SPI_InitTypeDef  SPI_InitStructure;

    /* 1. 打开 GPIOB / GPIOG 与 SPI3 时钟 */
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOB | RCC_AHB1Periph_GPIOG, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_SPI3, ENABLE);

    /* 1.1 板载 W25Q128 Flash 与 RFID 共用 PB3/PB4/PB5 这根 SPI 总线,
     *     其片选为 PB14(参见 1202-spi 例程)。复位后 PB14 是浮空输入,
     *     Flash 可能被误选中而抢占 MISO(PB4), 因此先把它拉高, 让 Flash 脱离总线 */
    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_14;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_OUT;
    GPIO_InitStructure.GPIO_OType = GPIO_OType_PP;
    GPIO_InitStructure.GPIO_PuPd  = GPIO_PuPd_UP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOB, &GPIO_InitStructure);
    GPIO_SetBits(GPIOB, GPIO_Pin_14);

    /* 2. PB3/PB4/PB5 复用为 SPI3 (AF6) */
    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_3 | GPIO_Pin_4 | GPIO_Pin_5;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_AF;
    GPIO_InitStructure.GPIO_OType = GPIO_OType_PP;
    GPIO_InitStructure.GPIO_PuPd  = GPIO_PuPd_UP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOB, &GPIO_InitStructure);

    GPIO_PinAFConfig(GPIOB, GPIO_PinSource3, GPIO_AF_SPI3);   /* SCK  */
    GPIO_PinAFConfig(GPIOB, GPIO_PinSource4, GPIO_AF_SPI3);   /* MISO */
    GPIO_PinAFConfig(GPIOB, GPIO_PinSource5, GPIO_AF_SPI3);   /* MOSI */

    /* 3. PG7=CS, PG8=RST 推挽输出, 默认置高 */
    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_7 | GPIO_Pin_8;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_OUT;
    GPIO_InitStructure.GPIO_OType = GPIO_OType_PP;
    GPIO_InitStructure.GPIO_PuPd  = GPIO_PuPd_UP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOG, &GPIO_InitStructure);

    MFRC522_CS_SET();
    MFRC522_RST_SET();

    /* 4. SPI3: 主机 / 8bit / 模式0 / MSB / 软件 NSS
     *    APB1=42MHz, 64 分频 -> 656kHz, 远低于 RC522 的 10MHz 上限 */
    SPI_I2S_DeInit(SPI3);
    SPI_InitStructure.SPI_Direction         = SPI_Direction_2Lines_FullDuplex;
    SPI_InitStructure.SPI_Mode              = SPI_Mode_Master;
    SPI_InitStructure.SPI_DataSize          = SPI_DataSize_8b;
    SPI_InitStructure.SPI_CPOL              = SPI_CPOL_Low;
    SPI_InitStructure.SPI_CPHA              = SPI_CPHA_1Edge;
    SPI_InitStructure.SPI_NSS               = SPI_NSS_Soft;
    SPI_InitStructure.SPI_BaudRatePrescaler = SPI_BaudRatePrescaler_64;
    SPI_InitStructure.SPI_FirstBit          = SPI_FirstBit_MSB;
    SPI_InitStructure.SPI_CRCPolynomial     = 7;
    SPI_Init(SPI3, &SPI_InitStructure);

    SPI_Cmd(SPI3, ENABLE);
}

/* 单字节收发: 发送 tx, 返回同时收到的 rx */
static u8 SPI3_RW(u8 tx)
{
    while (SPI_I2S_GetFlagStatus(SPI3, SPI_I2S_FLAG_TXE) == RESET);
    SPI_I2S_SendData(SPI3, tx);
    while (SPI_I2S_GetFlagStatus(SPI3, SPI_I2S_FLAG_RXNE) == RESET);
    return SPI_I2S_ReceiveData(SPI3);
}

/*------------------------------------------------------------------
 * 寄存器读写: 写 = 0XXXXXX0, 读 = 1XXXXXX0
 *----------------------------------------------------------------*/
void Write_MFRC522(u8 addr, u8 val)
{
    MFRC522_CS_CLR();
    SPI3_RW((addr << 1) & 0x7E);
    SPI3_RW(val);
    MFRC522_CS_SET();
}

u8 Read_MFRC522(u8 addr)
{
    u8 val;
    MFRC522_CS_CLR();
    SPI3_RW(((addr << 1) & 0x7E) | 0x80);
    val = SPI3_RW(0x00);
    MFRC522_CS_SET();
    return val;
}

void SetBitMask(u8 reg, u8 mask)
{
    u8 tmp = Read_MFRC522(reg);
    Write_MFRC522(reg, tmp | mask);
}

void ClearBitMask(u8 reg, u8 mask)
{
    u8 tmp = Read_MFRC522(reg);
    Write_MFRC522(reg, tmp & (~mask));
}

/*------------------------------------------------------------------
 * 天线开关 (开/关之间至少间隔 1ms)
 *----------------------------------------------------------------*/
void AntennaOn(void)
{
    u8 temp = Read_MFRC522(TxControlReg);
    if ((temp & 0x03) != 0x03)
        SetBitMask(TxControlReg, 0x03);
}

void AntennaOff(void)
{
    ClearBitMask(TxControlReg, 0x03);
}

/*------------------------------------------------------------------
 * 硬复位(RST 引脚) + 软复位
 *----------------------------------------------------------------*/
void MFRC522_Reset(void)
{
    MFRC522_RST_CLR();
    delay_ms(10);
    MFRC522_RST_SET();
    delay_ms(10);

    Write_MFRC522(CommandReg, PCD_RESETPHASE);
    delay_ms(10);
}

u8 MFRC522_ReadVersion(void)
{
    g_mfrc522_version = Read_MFRC522(VersionReg);
    return g_mfrc522_version;
}

/*------------------------------------------------------------------
 * 初始化, 返回版本号
 *----------------------------------------------------------------*/
u8 MFRC522_Init(void)
{
    u8 i;

    MFRC522_SPI3_Init();
    MFRC522_Reset();

    /* 等待软复位完成(PowerDown 位清零) */
    for (i = 0; i < 100; i++)
    {
        if ((Read_MFRC522(CommandReg) & 0x10) == 0)
            break;
        delay_ms(1);
    }

    /* 定时器: TPrescaler*TReload/6.78MHz = 0xD3E*50/6.78MHz ≈ 25ms */
    Write_MFRC522(TModeReg,      0x8D);   /* TAuto=1, 自动计数 */
    Write_MFRC522(TPrescalerReg, 0x3E);
    Write_MFRC522(TReloadRegL,   0x32);
    Write_MFRC522(TReloadRegH,   0x00);
    Write_MFRC522(TxAutoReg,     0x40);   /* 100% ASK */
    Write_MFRC522(ModeReg,       0x3D);   /* CRC 初值 0x6363 */
    Write_MFRC522(CommandReg,    PCD_IDLE);

    delay_ms(5);
    AntennaOn();                          /* 打开天线 */

    g_mfrc522_dbg[0] = MFRC522_ReadVersion();
    return g_mfrc522_version;
}

/*------------------------------------------------------------------
 * RC522 与 ISO14443A 卡通讯
 *----------------------------------------------------------------*/
u8 MFRC522_ToCard(u8 command, u8 *sendData, u8 sendLen, u8 *backData, u16 *backLen)
{
    u8  status  = MI_ERR;
    u8  irqEn   = 0x00;
    u8  waitIRq = 0x00;
    u8  lastBits;
    u8  n;
    u16 i;

    if (backLen != 0)
        *backLen = 0;

    switch (command)
    {
        case PCD_AUTHENT:
            irqEn   = 0x12;
            waitIRq = 0x10;
            break;
        case PCD_TRANSCEIVE:
            irqEn   = 0x77;
            waitIRq = 0x30;
            break;
        default:
            break;
    }

    Write_MFRC522(ComIEnReg, irqEn | 0x80);
    ClearBitMask(ComIrqReg, 0x80);           /* 清中断标志 */
    SetBitMask(FIFOLevelReg, 0x80);          /* FlushBuffer */
    Write_MFRC522(CommandReg, PCD_IDLE);

    for (i = 0; i < sendLen; i++)
        Write_MFRC522(FIFODataReg, sendData[i]);

    Write_MFRC522(CommandReg, command);
    if (command == PCD_TRANSCEIVE)
        SetBitMask(BitFramingReg, 0x80);     /* StartSend = 1 */

    /* 等待收发完成, 约 110ms 超时 */
    i = 3000;
    do
    {
        n = Read_MFRC522(ComIrqReg);
        i--;
    } while ((i != 0) && !(n & 0x01) && !(n & waitIRq));

    g_mfrc522_dbg[7] = n;
    if (i == 0)
        g_mfrc522_dbg[4] = Read_MFRC522(CommandReg);   /* 超时: 看芯片是否掉电(PowerDown=0x10) */

    ClearBitMask(BitFramingReg, 0x80);       /* StartSend = 0 */

    if (i != 0)
    {
        u8 err = Read_MFRC522(ErrorReg);
        g_mfrc522_dbg[4] = err;

        if (!(err & 0x1B))                   /* BufferOvfl/CollErr/CRCErr/ProtocolErr */
        {
            if (n & irqEn & 0x01)
                status = MI_NOTAGERR;         /* 定时器超时: 无卡应答 */

            if (command == PCD_TRANSCEIVE)
            {
                n = Read_MFRC522(FIFOLevelReg);
                lastBits = Read_MFRC522(ControlReg) & 0x07;
                if (lastBits != 0)
                    *backLen = (n - 1) * 8 + lastBits;
                else
                    *backLen = n * 8;

                if (n == 0)
                    n = 1;
                if (n > MAX_LEN)
                    n = MAX_LEN;

                for (i = 0; i < n; i++)
                    backData[i] = Read_MFRC522(FIFODataReg);
            }
            status = MI_OK;
        }
        else
        {
            status = MI_ERR;
        }
    }

    /* 不再写 ControlReg=0x80(停止定时器): 本模块上该位不会自清,
     * 下一次 Transceive 的定时器就再也起不来, 命令会一直挂住 */
    Write_MFRC522(CommandReg, PCD_IDLE);

    return status;
}

/*------------------------------------------------------------------
 * 寻卡: reqMode = PICC_REQIDL(0x26) / PICC_REQALL(0x52)
 *       TagType 返回 2 字节 ATQA, Mifare S50 为 0x04 0x00
 *----------------------------------------------------------------*/
u8 MFRC522_Request(u8 reqMode, u8 *TagType)
{
    u8  status;
    u16 backBits;

    Write_MFRC522(BitFramingReg, 0x07);      /* 7bit 短帧 */
    TagType[0] = reqMode;
    status = MFRC522_ToCard(PCD_TRANSCEIVE, TagType, 1, TagType, &backBits);

    if ((status == MI_OK) && (backBits == 0x10))
    {
        g_mfrc522_dbg[6]++;
        g_mfrc522_dbg[1] = MI_OK;
        return MI_OK;
    }

    g_mfrc522_dbg[1] = MI_ERR;
    return MI_ERR;
}

/*------------------------------------------------------------------
 * 防冲撞: 读出 4 字节卡号 + 1 字节 BCC 校验
 *----------------------------------------------------------------*/
u8 MFRC522_Anticoll(u8 *serNum)
{
    u8  status;
    u8  i;
    u8  serNumCheck = 0;
    u16 unLen = 0;

    ClearBitMask(Status2Reg, 0x08);          /* 清 MFCrypto1On */
    ClearBitMask(CollReg, 0x80);             /* ValuesAfterColl = 0 */
    Write_MFRC522(BitFramingReg, 0x00);      /* 整字节收发 */

    serNum[0] = PICC_ANTICOLL1;
    serNum[1] = 0x20;
    status = MFRC522_ToCard(PCD_TRANSCEIVE, serNum, 2, serNum, &unLen);

    if (status == MI_OK)
    {
        for (i = 0; i < 4; i++)
            serNumCheck ^= serNum[i];
        if (serNumCheck != serNum[i])        /* 第 5 字节为异或校验 */
            status = MI_ERR;
    }

    SetBitMask(CollReg, 0x80);               /* ValuesAfterColl = 1 */

    g_mfrc522_dbg[2] = status;
    return status;
}

/*------------------------------------------------------------------
 * 计算 CRC16 (由芯片硬件完成)
 *----------------------------------------------------------------*/
void CalulateCRC(u8 *pIndata, u8 len, u8 *pOutData)
{
    u16 i;
    u8  n;

    ClearBitMask(DivIrqReg, 0x04);           /* CRCIrq = 0 */
    SetBitMask(FIFOLevelReg, 0x80);
    Write_MFRC522(CommandReg, PCD_IDLE);

    for (i = 0; i < len; i++)
        Write_MFRC522(FIFODataReg, *(pIndata + i));

    Write_MFRC522(CommandReg, PCD_CALCCRC);

    i = 1000;
    do
    {
        n = Read_MFRC522(DivIrqReg);
        i--;
    } while ((i != 0) && !(n & 0x04));

    pOutData[0] = Read_MFRC522(CRCResultRegL);
    pOutData[1] = Read_MFRC522(CRCResultRegH);
    Write_MFRC522(CommandReg, PCD_IDLE);
}

/*------------------------------------------------------------------
 * 选卡: 返回 SAK (0x08=S50/1K, 0x18=S70/4K), 0 表示失败
 *----------------------------------------------------------------*/
u8 MFRC522_SelectTag(u8 *serNum)
{
    u8  i;
    u8  status;
    u8  size;
    u16 recvBits;
    u8  buffer[9];

    buffer[0] = PICC_ANTICOLL1;
    buffer[1] = 0x70;
    buffer[6] = 0x00;
    for (i = 0; i < 4; i++)
    {
        buffer[i + 2] = *(serNum + i);
        buffer[6] ^= *(serNum + i);
    }
    CalulateCRC(buffer, 7, &buffer[7]);

    ClearBitMask(Status2Reg, 0x08);
    status = MFRC522_ToCard(PCD_TRANSCEIVE, buffer, 9, buffer, &recvBits);

    g_mfrc522_dbg[3] = (u8)recvBits;

    if ((status == MI_OK) && (recvBits == 0x18))
        size = buffer[0];
    else
        size = 0;

    return size;
}

/*------------------------------------------------------------------
 * 验证扇区密码: authMode 0x60=KeyA / 0x61=KeyB
 *----------------------------------------------------------------*/
u8 MFRC522_Auth(u8 authMode, u8 BlockAddr, u8 *Sectorkey, u8 *serNum)
{
    u8  status;
    u16 recvBits;
    u8  i;
    u8  buff[12];

    buff[0] = authMode;
    buff[1] = BlockAddr;
    for (i = 0; i < 6; i++)
        buff[i + 2] = *(Sectorkey + i);
    for (i = 0; i < 4; i++)
        buff[i + 8] = *(serNum + i);

    status = MFRC522_ToCard(PCD_AUTHENT, buff, 12, buff, &recvBits);

    if ((status != MI_OK) || (!(Read_MFRC522(Status2Reg) & 0x08)))
        status = MI_ERR;

    return status;
}

/*------------------------------------------------------------------
 * 读块(16 字节)
 *----------------------------------------------------------------*/
u8 MFRC522_Read(u8 blockAddr, u8 *recvData)
{
    u8  status;
    u16 unLen;

    recvData[0] = PICC_READ;
    recvData[1] = blockAddr;
    CalulateCRC(recvData, 2, &recvData[2]);

    status = MFRC522_ToCard(PCD_TRANSCEIVE, recvData, 4, recvData, &unLen);

    if ((status != MI_OK) || (unLen != 0x90))
        status = MI_ERR;

    return status;
}

/*------------------------------------------------------------------
 * 写块(16 字节)
 *----------------------------------------------------------------*/
u8 MFRC522_Write(u8 blockAddr, u8 *writeData)
{
    u8  status;
    u16 recvBits;
    u8  i;
    u8  buff[18];

    buff[0] = PICC_WRITE;
    buff[1] = blockAddr;
    CalulateCRC(buff, 2, &buff[2]);

    status = MFRC522_ToCard(PCD_TRANSCEIVE, buff, 4, buff, &recvBits);
    if ((status != MI_OK) || (recvBits != 4) || ((buff[0] & 0x0F) != 0x0A))
        status = MI_ERR;

    if (status == MI_OK)
    {
        for (i = 0; i < 16; i++)
            buff[i] = *(writeData + i);
        CalulateCRC(buff, 16, &buff[16]);

        status = MFRC522_ToCard(PCD_TRANSCEIVE, buff, 18, buff, &recvBits);
        if ((status != MI_OK) || (recvBits != 4) || ((buff[0] & 0x0F) != 0x0A))
            status = MI_ERR;
    }
    return status;
}

/*------------------------------------------------------------------
 * 使卡片进入休眠
 *----------------------------------------------------------------*/
void MFRC522_Halt(void)
{
    u16 unLen;
    u8  buff[4];

    buff[0] = PICC_HALT;
    buff[1] = 0;
    CalulateCRC(buff, 2, &buff[2]);
    MFRC522_ToCard(PCD_TRANSCEIVE, buff, 4, buff, &unLen);
}

/*------------------------------------------------------------------
 * 完整读卡: 寻卡 -> 防冲撞 -> 选卡
 *  uid : 输出 4 字节卡号;  atqa: 输出 2 字节卡类型
 *  返回 MI_OK 表示成功
 *----------------------------------------------------------------*/
u8 MFRC522_ReadCard(u8 *uid, u8 *atqa)
{
    u8 status = MI_ERR;
    u8 uid5[5];
    u8 sak;
    u8 retry;

    /* 芯片自愈: 若芯片被复位(掉电)或天线被关掉, 重新初始化一次 */
    if (((Read_MFRC522(CommandReg) & 0x10) != 0) ||
        ((Read_MFRC522(TxControlReg) & 0x03) != 0x03))
    {
        g_mfrc522_dbg[5]++;
        MFRC522_Init();
    }

    /* 寻卡. 卡片一旦应答就进入 READY 状态, 只有射频场中断(掉电)才能回到 IDLE,
     * 所以失败时先关断-重开天线, 让场内的卡重新上电, 再试 */
    for (retry = 0; retry < 3; retry++)
    {
        if (retry > 0)
        {
            MFRC522_Init();                  /* 硬复位芯片, 射频场随之断开, 卡片掉电复位 */
            delay_ms(30);
        }

        status = MFRC522_Request(PICC_REQIDL, atqa);     /* REQA */
        if (status != MI_OK)
            status = MFRC522_Request(PICC_REQALL, atqa); /* WUPA */
        if (status == MI_OK)
            break;

        delay_ms(20);
    }

    g_mfrc522_dbg[1] = status;

    if (status != MI_OK)
    {
        g_card_status = MI_NOTAGERR;
        return MI_NOTAGERR;
    }

    /* 防冲撞: 失败可原地重发, 卡片在 READY 状态会重复应答 */
    delay_ms(2);
    status = MFRC522_Anticoll(uid5);
    if (status != MI_OK)
    {
        u8 ac_retry;
        for (ac_retry = 0; ac_retry < 5; ac_retry++)
        {
            delay_ms(5);
            status = MFRC522_Anticoll(uid5);
            if (status == MI_OK)
                break;
        }
    }

    if (status != MI_OK)
    {
        AntennaOff();                        /* 卡停在 READY, 复位射频场 */
        delay_ms(30);
        AntennaOn();
        delay_ms(30);
        g_card_status = MI_ERR;
        return MI_ERR;
    }

    /* 选卡 */
    sak = MFRC522_SelectTag(uid5);
    if (sak == 0)
    {
        AntennaOff();
        delay_ms(30);
        AntennaOn();
        delay_ms(30);
        g_card_status = MI_ERR;
        return MI_ERR;
    }

    uid[0] = uid5[0];
    uid[1] = uid5[1];
    uid[2] = uid5[2];
    uid[3] = uid5[3];

    g_card_uid[0] = uid[0];
    g_card_uid[1] = uid[1];
    g_card_uid[2] = uid[2];
    g_card_uid[3] = uid[3];
    g_card_count++;
    g_card_status = MI_OK;

    return MI_OK;
}

/*------------------------------------------------------------------
 * Fast idle poll (used by the main loop instead of MFRC522_ReadCard):
 *  - single REQA (0x26) only: a card put to HALT by MFRC522_Halt() stays
 *    silent until it leaves the field, so one card triggers once;
 *  - frame-wait timer shortened to ~8 ms (TReload 0x10 instead of 0x32):
 *    a poll with no card returns in <= ~8 ms, keeping LVGL/touch smooth;
 *  - no retries, no WUPA fallback, no delay_ms(20/30) on the fail path.
 * On success fills uid[4]/atqa[2] and returns MI_OK; caller must call
 * MFRC522_Halt() afterwards.
 *----------------------------------------------------------------*/
u8 MFRC522_PollCard(u8 *uid, u8 *atqa)
{
    u8 status;
    u8 uid5[5];
    u8 sak;

    /* chip self-heal if it was reset or the antenna got switched off */
    if (((Read_MFRC522(CommandReg) & 0x10) != 0) ||
        ((Read_MFRC522(TxControlReg) & 0x03) != 0x03))
    {
        MFRC522_Init();
    }

    /* short frame-wait timeout (~8 ms) for polling and for HALT/ANTICOLL */
    Write_MFRC522(TReloadRegL, 0x10);
    Write_MFRC522(TReloadRegH, 0x00);

    status = MFRC522_Request(PICC_REQIDL, atqa);
    if (status != MI_OK)
    {
        g_card_status = MI_NOTAGERR;
        return MI_NOTAGERR;
    }

    status = MFRC522_Anticoll(uid5);
    if (status != MI_OK)
    {
        delay_ms(1);
        status = MFRC522_Anticoll(uid5);
    }
    if (status != MI_OK)
    {
        AntennaOff();
        delay_ms(2);
        AntennaOn();
        delay_ms(2);
        g_card_status = MI_ERR;
        return MI_ERR;
    }

    sak = MFRC522_SelectTag(uid5);
    if (sak == 0)
    {
        AntennaOff();
        delay_ms(2);
        AntennaOn();
        delay_ms(2);
        g_card_status = MI_ERR;
        return MI_ERR;
    }

    uid[0] = uid5[0];
    uid[1] = uid5[1];
    uid[2] = uid5[2];
    uid[3] = uid5[3];
    g_card_uid[0] = uid[0];
    g_card_uid[1] = uid[1];
    g_card_uid[2] = uid[2];
    g_card_uid[3] = uid[3];
    g_card_count++;
    g_card_status = MI_OK;
    return MI_OK;
}
