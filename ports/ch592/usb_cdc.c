// USB CDC-ACM driver for CH592, adapted from resources/Poki/main/usb.c.
//
// Poki's usb.c implements two USB personalities selected at runtime by
// usb_work_mode: a CDC-ACM serial port and a CH341-compatible vendor-class
// bridge. This file keeps the CDC-ACM path only (device/config descriptors,
// EP0 control transfer handling, EP1 bulk data, EP4 notification endpoint)
// and drops the vendor mode, the CH341 register emulation, and the
// CDC<->UART bridge glue. See .superpowers/sdd/task-5-report.md for the
// full keep/drop ledger.
//
// Comments carried over from the original file are in GBK and will show as
// mojibake in a UTF-8 terminal; left as-is per task instructions.

#include "py/runtime.h"
#include "shared/runtime/interrupt_char.h"
#include "usb_cdc.h"

#include "CH59x_common.h"
#include <string.h>

#define CDC_RX_RING 256

static uint8_t rx_ring[CDC_RX_RING];
static volatile uint16_t rx_w, rx_r;

// See usb_cdc.h: gates mp_sched_keyboard_interrupt() until mp_init() has run.
static volatile bool mp_ready = false;

void usb_cdc_set_mp_ready(bool ready) {
    mp_ready = ready;
}

static void usb_cdc_rx_intake(const uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (mp_ready && buf[i] == mp_interrupt_char) {
            mp_sched_keyboard_interrupt();
            continue;
        }
        uint16_t next = (uint16_t)((rx_w + 1) % CDC_RX_RING);
        if (next != rx_r) { // full: drop newest byte
            rx_ring[rx_w] = buf[i];
            rx_w = next;
        }
    }
}

int usb_cdc_rx_get(void) {
    if (rx_r == rx_w) {
        return -1;
    }
    int c = rx_ring[rx_r];
    rx_r = (uint16_t)((rx_r + 1) % CDC_RX_RING);
    return c;
}

/* ---------------------------------------------------------------------- */
/* Below adapted from resources/Poki/main/usb.c (CDC-ACM path only).      */
/* ---------------------------------------------------------------------- */

#define THIS_ENDP0_SIZE 64
#define MAX_PACKET_SIZE 64

volatile bool terminal_connected = false;
volatile bool terminal_ctrl = false;

bool usb_cdc_connected(void) {
    return terminal_connected;
}

/* CDC�豸������ */
const UINT8 TAB_USB_CDC_DEV_DES[18] =
    {
        0x12,
        0x01,
        0x10,
        0x01,
        0x02,
        0x00,
        0x00,
        0x40,
        0x86, 0x1a,
        0x40, 0x80,
        0x00, 0x30,
        0x01, // �����ߵ��ַ���������������ֵ
        0x02, // ��Ʒ���ַ���������������ֵ
        0x03, // ��ŵ��ַ���������������ֵ
        0x01  // �������õ���Ŀ
};

/* CDC���������� */
const UINT8 TAB_USB_CDC_CFG_DES[] =
    {
        0x09, 0x02, 0x43, 0x00, 0x02, 0x01, 0x00, 0x80, 0x30,

        // ����Ϊ�ӿ�0��CDC�ӿڣ�������
        0x09, 0x04, 0x00, 0x00, 0x01, 0x02, 0x02, 0x01, 0x00,

        0x05, 0x24, 0x00, 0x10, 0x01,
        0x04, 0x24, 0x02, 0x02,
        0x05, 0x24, 0x06, 0x00, 0x01,
        0x05, 0x24, 0x01, 0x01, 0x00,

        0x07, 0x05, 0x84, 0x03, 0x08, 0x00, 0x01, // �ж��ϴ��˵�������

        // ����Ϊ�ӿ�1�����ݽӿڣ�������
        0x09, 0x04, 0x01, 0x00, 0x02, 0x0a, 0x00, 0x00, 0x00,

        0x07, 0x05, 0x01, 0x02, 0x40, 0x00, 0x00, // �˵�������
        0x07, 0x05, 0x81, 0x02, 0x40, 0x00, 0x00, // �˵�������
};

/* �豸�޶������� */
const UINT8 My_QueDescr[] = {0x0A, 0x06, 0x00, 0x02, 0xFF, 0x00, 0xFF, 0x40, 0x01, 0x00};

UINT8 TAB_CDC_LINE_CODING[] =
    {
        0x85, /* baud rate*/
        0x20,
        0x00,
        0x00,
        0x00, /* stop bits-1*/
        0x00, /* parity - none*/
        0x08  /* no. of bits 8*/
};

// ����������
const UINT8 TAB_USB_LID_STR_DES[] = {0x04, 0x03, 0x09, 0x04};

const UINT8 USB_DEV_PARA_CDC_SERIAL_STR[] = "WCH121212TS1";
const UINT8 USB_DEV_PARA_CDC_PRODUCT_STR[] = "USB2.0 To Serial Port";
const UINT8 USB_DEV_PARA_CDC_MANUFACTURE_STR[] = "YUDU-ROBOTICS";

// The string-descriptor path below (case 1/2/3, ~line 461) builds
// `ep0_str_len * 2 + 2` bytes (UTF-16LE-ish encoding: 2 bytes/char + a
// 2-byte header) into ep0_send_buf[128] with no length check of its own.
// ep0_str_len is `(UINT8)strlen(...)` of one of these three literals, so
// that write only fits provably if each literal is <= 63 chars: 63*2+2 ==
// 128 exactly; 64*2+2 == 130 would overflow. sizeof(...)-1 (drop the NUL)
// is a compile-time constant for a string-literal-initialized array, so
// this is checked at build time rather than trusted as a comment
// (final-review finding #11).
MP_STATIC_ASSERT(sizeof(USB_DEV_PARA_CDC_SERIAL_STR) - 1 <= 63);
MP_STATIC_ASSERT(sizeof(USB_DEV_PARA_CDC_PRODUCT_STR) - 1 <= 63);
MP_STATIC_ASSERT(sizeof(USB_DEV_PARA_CDC_MANUFACTURE_STR) - 1 <= 63);

typedef struct DevInfo
{
  UINT8 UsbConfig;    // USB���ñ�־
  UINT8 UsbAddress;   // USB�豸��ַ
  UINT8 gSetupReq;    /* USB���ƴ��������� */
  UINT8 gSetupLen;    /* USB���ƴ��䴫�䳤�� */
  UINT8 gUsbInterCfg; /* USB�豸�ӿ����� */
  UINT8 gUsbFlag;     /* USB�豸���ֲ�����־,λ0=���߸�λ,λ1=��ȡ�豸������,λ2=���õ�ַ,λ3=��ȡ����������,λ4=�������� */
} DevInfo_Parm;

/* �豸��Ϣ */
DevInfo_Parm devinf;
UINT8 SetupReqCode, SetupLen;

/* �˵�Ӳ�������������Ļ����� */
// NOTE: R8_UEP4_1_MOD enables EP4 TX whose DMA window is Ep0Buffer+64. EP4 IN must never be armed while this buffer is 64 B — resize to 2*MAX_PACKET_SIZE first.
__attribute__((aligned(4))) UINT8 Ep0Buffer[MAX_PACKET_SIZE]; // �˵�0 �շ�����

// EP1 is used for both directions (OUT at offset 0, IN at offset 64) since
// R8_UEP4_1_MOD enables both RB_UEP1_RX_EN and RB_UEP1_TX_EN below, so the
// DMA region needs 2*MAX_PACKET_SIZE like the (dropped) vendor-mode EP2/EP3
// buffers did.
__attribute__((aligned(4))) UINT8 Ep1Buffer[2 * MAX_PACKET_SIZE]; // OUT & IN

// Line Code�ṹ
typedef struct __PACKED _LINE_CODE
{
  UINT32 BaudRate;  /* ������ */
  UINT8 StopBits;   /* ֹͣλ������0��1ֹͣλ��1��1.5ֹͣλ��2��2ֹͣλ */
  UINT8 ParityType; /* У��λ��0��None��1��Odd��2��Even��3��Mark��4��Space */
  UINT8 DataBits;   /* ����λ������5��6��7��8��16 */
} LINE_CODE, *PLINE_CODE;

/* ��������������� */
LINE_CODE Uart0Para;

/* CDC���õĴ��� */
UINT8 CDCSetSerIdx = 0;
UINT8 CDCSer0ParaChange = 0;

typedef struct _USB_SETUP_REQ_
{
  UINT8 bRequestType;
  UINT8 bRequest;
  UINT8 wValueL;
  UINT8 wValueH;
  UINT8 wIndexL;
  UINT8 wIndexH;
  UINT8 wLengthL;
  UINT8 wLengthH;
} USB_SETUP_REQ_t;

#define UsbSetupBuf ((USB_SETUP_REQ_t *)Ep0Buffer)

/* USB���涨�壬���ж˵�ȫ������ */
/* �˵�1 -- IN״̬ */
UINT8 Ep1DataINFlag = 0;

/* �˵�1�´����� */
UINT8 Ep1DataOUTFlag = 0;
UINT8 Ep1DataOUTLen = 0;
__attribute__((aligned(4))) UINT8 Ep1OUTDataBuf[MAX_PACKET_SIZE];

/* ����USB�жϵ�״̬ ->�ĳɼ���Ĳ�����ʽ */
#define USB_IRQ_FLAG_NUM 8

UINT8 usb_irq_w_idx = 0;
UINT8 usb_irq_r_idx = 0;

volatile UINT8 usb_irq_len[USB_IRQ_FLAG_NUM];
volatile UINT8 usb_irq_pid[USB_IRQ_FLAG_NUM];
volatile UINT8 usb_irq_flag[USB_IRQ_FLAG_NUM];

/* �˵�0ö���ϴ�֡���� */
// Largest payload ever staged is the 67-byte CDC configuration descriptor; 128 leaves headroom for string descriptors.
UINT8 ep0_send_buf[128];

/**********************************************************/
UINT8 DevConfig;
UINT16 SetupReqLen;
const UINT8 *pDescr;

/* Character Size */
#define HAL_UART_5_BITS_PER_CHAR 5
#define HAL_UART_6_BITS_PER_CHAR 6
#define HAL_UART_7_BITS_PER_CHAR 7
#define HAL_UART_8_BITS_PER_CHAR 8

/* Stop Bits */
#define HAL_UART_ONE_STOP_BIT 1
#define HAL_UART_TWO_STOP_BITS 2

/* Parity settings */
#define HAL_UART_NO_PARITY 0x00    // ��У��
#define HAL_UART_ODD_PARITY 0x01   // ��У��
#define HAL_UART_EVEN_PARITY 0x02  // żУ��
#define HAL_UART_MARK_PARITY 0x03  // ��1 mark
#define HAL_UART_SPACE_PARITY 0x04 // �հ�λ space

/* �˵�״̬���ú��� */
void USBDevEPnINSetStatus(UINT8 ep_num, UINT8 type, UINT8 sta);

/* endpoints enumeration */
#define ENDP0 0x00
#define ENDP1 0x01

/* ENDP x Type */
#define ENDP_TYPE_IN 0x00  /* ENDP is IN Type */
#define ENDP_TYPE_OUT 0x01 /* ENDP is OUT Type */

/* �˵�Ӧ��״̬���� */
/* IN */
#define IN_ACK 0
#define IN_NAK 2

/* jUSB�豸���ֱ�־λ���� */
#define DEF_BIT_USB_ADDRESS 0x04  /* ���ù���ַ��־ */
#define DEF_BIT_USB_SET_CFG 0x10  /* ���ù�����ֵ��־ */

/* �жϴ������� */
__attribute__((interrupt("WCH-Interrupt-fast")))
__attribute__((section(".highcode"))) void
USB_IRQHandler(void)
{
  UINT8 j;

  if (R8_USB_INT_FG & RB_UIF_TRANSFER)
  {
    /* ��setup������ */
    if ((R8_USB_INT_ST & MASK_UIS_TOKEN) != MASK_UIS_TOKEN)
    { // �ǿ���
      /* ֱ��д�� */
      usb_irq_flag[usb_irq_w_idx] = 1;
      usb_irq_pid[usb_irq_w_idx] = R8_USB_INT_ST; //& 0x3f;//(0x30 | 0x0F);
      usb_irq_len[usb_irq_w_idx] = R8_USB_RX_LEN;

      switch (usb_irq_pid[usb_irq_w_idx] & 0x3f)
      { // ������ǰ�Ķ˵�
      case UIS_TOKEN_OUT | 1:
      {
        if (R8_USB_INT_FG & RB_U_TOG_OK)
        { // ��ͬ�������ݰ�������
          R8_UEP1_CTRL ^= RB_UEP_R_TOG;
          R8_UEP1_CTRL = (R8_UEP1_CTRL & 0xf3) | 0x08; // OUT_NAK
          /* �������� */
          for (j = 0; j < (MAX_PACKET_SIZE / 4); j++)
            ((UINT32 *)Ep1OUTDataBuf)[j] = ((UINT32 *)Ep1Buffer)[j];
        }
        else
          usb_irq_flag[usb_irq_w_idx] = 0;
      }
      break;
      case UIS_TOKEN_IN | 1:
      { // endpoint 1# �����˵��ϴ����
        R8_UEP1_CTRL ^= RB_UEP_T_TOG;
        R8_UEP1_CTRL = (R8_UEP1_CTRL & 0xfc) | IN_NAK; // IN_NAK
      }
      break;
      case UIS_TOKEN_OUT | 0:
      {                                                // endpoint 0
        if (R8_USB_INT_FG & RB_U_TOG_OK)               // ��ͬ�������ݰ�������
          R8_UEP0_CTRL = (R8_UEP0_CTRL & 0xf3) | 0x08; // OUT_NAK
        else
          usb_irq_flag[usb_irq_w_idx] = 0;
      }
      break;
      case UIS_TOKEN_IN | 0:
      {                                                // endpoint 0
        R8_UEP0_CTRL = (R8_UEP0_CTRL & 0xfc) | IN_NAK; // IN_NAK
      }
      break;
      }

      /* �е���һ��д��ַ */
      if (usb_irq_flag[usb_irq_w_idx])
      {
        usb_irq_w_idx++;
        if (usb_irq_w_idx >= USB_IRQ_FLAG_NUM)
          usb_irq_w_idx = 0;
      }

      R8_USB_INT_FG = RB_UIF_TRANSFER;
    }

    /* setup������ */
    if (R8_USB_INT_ST & RB_UIS_SETUP_ACT)
    {
      /* ��֮ǰ�Ĵ����ӹ� -- UIS_TOKEN_SETUP */
      /* ֱ��д�� */
      usb_irq_flag[usb_irq_w_idx] = 1;
      usb_irq_pid[usb_irq_w_idx] = UIS_TOKEN_SETUP | 0; // ����֮ǰ�ı�־
      usb_irq_len[usb_irq_w_idx] = 8;
      /* �е���һ��д��ַ */
      usb_irq_w_idx++;
      if (usb_irq_w_idx >= USB_IRQ_FLAG_NUM)
        usb_irq_w_idx = 0;

      R8_USB_INT_FG = RB_UIF_TRANSFER;
    }
  }
}

UINT8 Ep4DataINFlag;
UINT8 Ep4DataOUTFlag = 0;

/* ������ */
//  3.1 Requests---Abstract Control Model
#define DEF_SET_LINE_CODING 0x20 // Configures DTE rate, stop-bits, parity, and number-of-character
#define DEF_GET_LINE_CODING 0x21 // This request allows the host to find out the currently configured line coding.
#define DEF_SET_CONTROL_LINE_STATE 0x22

//  3.2 Notifications---Abstract Control Model
#define DEF_SERIAL_STATE 0x20

void usb_cdc_task(void) /* USB�жϷ������ (Poki: USB_IRQProcessHandler) */
{
  static PUINT8 pDescr;
  UINT8 len;
  UINT8 data_dir = 0; // ���ݷ���
  UINT8 i;

  {
    i = usb_irq_r_idx;

    if (usb_irq_flag[i])
    {
      usb_irq_r_idx++;
      if (usb_irq_r_idx >= USB_IRQ_FLAG_NUM)
        usb_irq_r_idx = 0;

      switch (usb_irq_pid[i] & 0x3f) // �����������ƺͶ˵��
      {
      case UIS_TOKEN_IN | 4: // endpoint 4# �����˵��ϴ����
      {
        Ep4DataINFlag = ~0;
        break;
      }
      case UIS_TOKEN_OUT | 1: // endpoint 1# �����˵��´����: CDC����
      {
        len = usb_irq_len[i];

        usb_cdc_rx_intake(Ep1OUTDataBuf, len);

        Ep1DataOUTFlag = 1;
        Ep1DataOUTLen = len;
        PFIC_DisableIRQ(USB_IRQn);
        R8_UEP1_CTRL = R8_UEP1_CTRL & 0xf3; // OUT_ACK
        PFIC_EnableIRQ(USB_IRQn);
        break;
      }
      case UIS_TOKEN_IN | 1: // endpoint 1# �ж϶˵��ϴ����
      {
        Ep1DataINFlag = 1;
        break;
      }
      case UIS_TOKEN_SETUP | 0: // endpoint 0# SETUP
      {
        len = usb_irq_len[i];
        if (len == sizeof(USB_SETUP_REQ))
        {
          SetupLen = UsbSetupBuf->wLengthL;
          if (UsbSetupBuf->wLengthH)
            SetupLen = 0xff;

          len = 0; // Ĭ��Ϊ�ɹ������ϴ�0����
          SetupReqCode = UsbSetupBuf->bRequest;

          /* ���ݷ��� */
          data_dir = USB_REQ_TYP_OUT;
          if (UsbSetupBuf->bRequestType & USB_REQ_TYP_IN)
            data_dir = USB_REQ_TYP_IN;

          /* ��׼���� */
          if ((UsbSetupBuf->bRequestType & USB_REQ_TYP_MASK) == USB_REQ_TYP_STANDARD)
          {
            switch (SetupReqCode) // ������
            {
            case USB_GET_DESCRIPTOR: // ��ȡ������
            {
              switch (UsbSetupBuf->wValueH)
              {
              case 1: // �豸������
              {
                memcpy(ep0_send_buf,
                       &TAB_USB_CDC_DEV_DES[0],
                       sizeof(TAB_USB_CDC_DEV_DES));

                pDescr = ep0_send_buf;
                len = sizeof(TAB_USB_CDC_DEV_DES);
                break;
              }
              case 2: // ����������
              {
                memcpy(ep0_send_buf,
                       &TAB_USB_CDC_CFG_DES[0],
                       sizeof(TAB_USB_CDC_CFG_DES));
                pDescr = ep0_send_buf;
                len = sizeof(TAB_USB_CDC_CFG_DES);
                break;
              }
              case 3: // �ַ���������
              {
                switch (UsbSetupBuf->wValueL)
                {
                case 0: // ����������
                {
                  pDescr = (PUINT8)(&TAB_USB_LID_STR_DES[0]);
                  len = sizeof(TAB_USB_LID_STR_DES);

                  break;
                }
                case 1: // iManufacturer
                case 2: // iProduct
                case 3: // iSerialNumber
                {
                  UINT8 ep0_str_len;
                  UINT8 *p_send;
                  UINT8 *manu_str;
                  UINT8 tmp;

                  /* ȡ���� */
                  manu_str = NULL;
                  if (UsbSetupBuf->wValueL == 1)
                    manu_str = (UINT8 *)USB_DEV_PARA_CDC_MANUFACTURE_STR;
                  else if (UsbSetupBuf->wValueL == 2)
                    manu_str = (UINT8 *)USB_DEV_PARA_CDC_PRODUCT_STR;
                  else if (UsbSetupBuf->wValueL == 3)
                    manu_str = (UINT8 *)USB_DEV_PARA_CDC_SERIAL_STR;
                  ep0_str_len = (UINT8)strlen((char *)manu_str);
                  p_send = ep0_send_buf;
                  *p_send++ = ep0_str_len * 2 + 2;
                  *p_send++ = 0x03;
                  for (tmp = 0; tmp < ep0_str_len; tmp++)
                  {
                    *p_send++ = manu_str[tmp];
                    *p_send++ = 0x00;
                  }

                  pDescr = ep0_send_buf;
                  len = ep0_send_buf[0];

                  break;
                }
                default:
                  len = 0xFF; // ��֧�ֵ�����������
                  break;
                }
                break;
              }
              case 6: // �豸�޶�������
              {
                pDescr = (PUINT8)(&My_QueDescr[0]);
                len = sizeof(My_QueDescr);
                break;
              }
              default:
                len = 0xFF; // ��֧�ֵ�����������
                break;
              }
              if (SetupLen > len)
                SetupLen = len;                                                 // �����ܳ���
              len = (SetupLen >= THIS_ENDP0_SIZE) ? THIS_ENDP0_SIZE : SetupLen; // ���δ��䳤��
              memcpy(Ep0Buffer, pDescr, len);                                   /* �����ϴ����� */
              SetupLen -= len;
              pDescr += len;

              break;
            }
            case USB_SET_ADDRESS: // ���õ�ַ
            {
              devinf.gUsbFlag |= DEF_BIT_USB_ADDRESS;
              devinf.UsbAddress = UsbSetupBuf->wValueL; // �ݴ�USB�豸��ַ

              break;
            }
            case USB_GET_CONFIGURATION:
            {
              Ep0Buffer[0] = devinf.UsbConfig;
              if (SetupLen >= 1)
                len = 1;

              break;
            }
            case USB_SET_CONFIGURATION:
            {
              devinf.gUsbFlag |= DEF_BIT_USB_SET_CFG;
              devinf.UsbConfig = UsbSetupBuf->wValueL;
              break;
            }
            case USB_CLEAR_FEATURE:
            {
              len = 0;
              /* ����豸 */
              if ((UsbSetupBuf->bRequestType & USB_REQ_RECIP_MASK) == USB_REQ_RECIP_DEVICE)
              {
                R8_UEP1_CTRL = (R8_UEP1_CTRL & (~(RB_UEP_T_TOG | MASK_UEP_T_RES))) | UEP_T_RES_NAK;
                R8_UEP4_CTRL = (R8_UEP4_CTRL & (~(RB_UEP_T_TOG | MASK_UEP_T_RES))) | UEP_T_RES_NAK;

                // ״̬������λ
                Ep1DataINFlag = 1;
                Ep4DataINFlag = 1;

                Ep1DataOUTFlag = 0;
                Ep4DataOUTFlag = 0;
              }
              else if ((UsbSetupBuf->bRequestType & USB_REQ_RECIP_MASK) == USB_REQ_RECIP_ENDP) // �˵�
              {
                switch (UsbSetupBuf->wIndexL) // �ж϶˵�
                {
                case 0x84:
                  R8_UEP4_CTRL = (R8_UEP4_CTRL & (~(RB_UEP_T_TOG | MASK_UEP_T_RES))) | UEP_T_RES_NAK;
                  break;
                case 0x81:
                  R8_UEP1_CTRL = (R8_UEP1_CTRL & (~(RB_UEP_T_TOG | MASK_UEP_T_RES))) | UEP_T_RES_NAK;
                  break;
                case 0x01:
                  R8_UEP1_CTRL = (R8_UEP1_CTRL & (~(RB_UEP_R_TOG | MASK_UEP_R_RES))) | UEP_R_RES_ACK;
                  break;
                default:
                  len = 0xFF;
                  break;
                }
              }
              else
                len = 0xFF; // ���Ƕ˵㲻֧��

              break;
            }
            case USB_GET_INTERFACE:
            {
              Ep0Buffer[0] = 0x00;
              if (SetupLen >= 1)
                len = 1;
              break;
            }
            case USB_GET_STATUS:
            {
              Ep0Buffer[0] = 0x00;
              Ep0Buffer[1] = 0x00;
              if (SetupLen >= 2)
                len = 2;
              else
                len = SetupLen;
              break;
            }
            default:
              len = 0xFF; // ����ʧ��
              break;
            }
          }
          /* ������ */
          else if ((UsbSetupBuf->bRequestType & USB_REQ_TYP_MASK) == USB_REQ_TYP_CLASS)
          {
            /* �����´� */
            if (data_dir == USB_REQ_TYP_OUT)
            {
              switch (SetupReqCode) // ������
              {
              case DEF_SET_LINE_CODING: /* SET_LINE_CODING */
              {
                if (Ep0Buffer[4] == 0x00)
                {
                  CDCSetSerIdx = 0;
                  len = 0x00;
                }
                else if (Ep0Buffer[4] == 0x02)
                {
                  CDCSetSerIdx = 1;
                  len = 0x00;
                }
                else
                  len = 0xFF;
                break;
              }
              case DEF_SET_CONTROL_LINE_STATE: /* SET_CONTROL_LINE_STATE */
              {
                /* ��·״̬ */
                terminal_ctrl = Ep0Buffer[2];
                terminal_connected = terminal_ctrl;
                len = 0;
                break;
              }
              default:
              {
                len = 0xFF; // ����ʧ��
                break;
              }
              }
            }
            /* �豸�ϴ� */
            else
            {
              switch (SetupReqCode) // ������
              {
              case DEF_GET_LINE_CODING: /* GET_LINE_CODING */
              {
                pDescr = Ep0Buffer;
                len = sizeof(LINE_CODE);
                ((PLINE_CODE)Ep0Buffer)->BaudRate = Uart0Para.BaudRate;
                ((PLINE_CODE)Ep0Buffer)->StopBits = Uart0Para.StopBits;
                ((PLINE_CODE)Ep0Buffer)->ParityType = Uart0Para.ParityType;
                ((PLINE_CODE)Ep0Buffer)->DataBits = Uart0Para.DataBits;
                break;
              }
              case DEF_SERIAL_STATE:
              {
                // SetupLen �ж��ܳ���
                len = 2;
                CDCSetSerIdx = 0;
                Ep0Buffer[0] = 0;
                Ep0Buffer[1] = 0;
                break;
              }
              default:
              {
                len = 0xFF; // ����ʧ��
                break;
              }
              }
            }
          }

          else
            len = 0xFF; /* ʧ�� (vendor-class / unsupported request type) */
        }
        else
        {
          len = 0xFF; // SETUP�����ȴ���
        }
        if (len == 0xFF) // ����ʧ��
        {
          SetupReqCode = 0xFF;
          PFIC_DisableIRQ(USB_IRQn);
          R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_STALL | UEP_T_RES_STALL; // STALL
          PFIC_EnableIRQ(USB_IRQn);
        }
        else if (len <= THIS_ENDP0_SIZE) // �ϴ����ݻ���״̬�׶η���0���Ȱ�
        {
          if (SetupReqCode == USB_SET_ADDRESS) // ���õ�ַ 0x05
          {
            PFIC_DisableIRQ(USB_IRQn);
            R8_UEP0_T_LEN = len;
            R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_ACK; // Ĭ�����ݰ���DATA1
            PFIC_EnableIRQ(USB_IRQn);
          }
          else if (SetupReqCode == USB_SET_CONFIGURATION) // ��������ֵ 0x09
          {
            PFIC_DisableIRQ(USB_IRQn);
            R8_UEP0_T_LEN = len;
            R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_ACK; // Ĭ�����ݰ���DATA1
            PFIC_EnableIRQ(USB_IRQn);
          }
          else if (SetupReqCode == USB_GET_DESCRIPTOR) // ��ȡ������  0x06
          {
            R8_UEP0_T_LEN = len;
            PFIC_DisableIRQ(USB_IRQn);
            R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_ACK; // Ĭ�����ݰ���DATA1
            PFIC_EnableIRQ(USB_IRQn);
          }
          else if (SetupReqCode == DEF_SET_CONTROL_LINE_STATE) // 0x22
          {
            PFIC_DisableIRQ(USB_IRQn);
            R8_UEP0_T_LEN = len;
            R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_ACK; // Ĭ�����ݰ���DATA1
            PFIC_EnableIRQ(USB_IRQn);
          }
          else if (SetupReqCode == USB_CLEAR_FEATURE) // 0x01
          {
            PFIC_DisableIRQ(USB_IRQn);
            R8_UEP0_T_LEN = len;
            R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_ACK; // Ĭ�����ݰ���DATA1
            PFIC_EnableIRQ(USB_IRQn);
          }
          else
          {
            if (data_dir == USB_REQ_TYP_IN) // ��ǰ��Ҫ�ϴ�
            {
              PFIC_DisableIRQ(USB_IRQn);
              R8_UEP0_T_LEN = len;
              R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_ACK; // Ĭ�����ݰ���DATA1
              PFIC_EnableIRQ(USB_IRQn);
            }
            else // ��ǰ��Ҫ�´�
            {
              PFIC_DisableIRQ(USB_IRQn);
              R8_UEP0_T_LEN = len;
              R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_NAK; // Ĭ�����ݰ���DATA1
              PFIC_EnableIRQ(USB_IRQn);
            }
          }
        }
        else // �´����ݻ�����
        {
          // ��Ȼ��δ��״̬�׶Σ�������ǰԤ���ϴ�0�������ݰ��Է�������ǰ����״̬�׶�
          R8_UEP0_T_LEN = 0;
          PFIC_DisableIRQ(USB_IRQn);
          R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_ACK; // Ĭ�����ݰ���DATA1
          PFIC_EnableIRQ(USB_IRQn);
        }
        break;
      }
      case UIS_TOKEN_IN | 0: // endpoint 0# IN  UIS_TOKEN_IN
      {
        switch (SetupReqCode)
        {
        /* �򵥵Ĵ���SETUP������ */
        case USB_GET_DESCRIPTOR: // 0x06  ��ȡ������
        {
          len = (SetupLen >= THIS_ENDP0_SIZE) ? THIS_ENDP0_SIZE : SetupLen; // ���δ��䳤��
          memcpy(Ep0Buffer, pDescr, len);                                   /* �����ϴ����� */
          SetupLen -= len;
          pDescr += len;

          if (len)
          {
            R8_UEP0_T_LEN = len;
            PFIC_DisableIRQ(USB_IRQn);
            R8_UEP0_CTRL ^= RB_UEP_T_TOG;
            USBDevEPnINSetStatus(ENDP0, ENDP_TYPE_IN, IN_ACK);
            PFIC_EnableIRQ(USB_IRQn);
          }
          else
          {
            R8_UEP0_T_LEN = len;
            PFIC_DisableIRQ(USB_IRQn);
            R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_NAK;
            PFIC_EnableIRQ(USB_IRQn);
          }
          break;
        }
        case USB_SET_ADDRESS: // 0x05
        {
          R8_USB_DEV_AD = (R8_USB_DEV_AD & RB_UDA_GP_BIT) | (devinf.UsbAddress);
          PFIC_DisableIRQ(USB_IRQn);
          R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_NAK;
          PFIC_EnableIRQ(USB_IRQn);

          break;
        }
        case DEF_GET_LINE_CODING: // 0x21
        {
          PFIC_DisableIRQ(USB_IRQn);
          R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_ACK | UEP_T_RES_NAK;
          PFIC_EnableIRQ(USB_IRQn);

          break;
        }
        case DEF_SET_LINE_CODING: // 0x20
        {
          PFIC_DisableIRQ(USB_IRQn);
          R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_NAK;
          PFIC_EnableIRQ(USB_IRQn);
          break;
        }
        default:
        {
          R8_UEP0_T_LEN = 0; // ״̬�׶�����жϻ�����ǿ���ϴ�0�������ݰ��������ƴ���
          PFIC_DisableIRQ(USB_IRQn);
          R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_NAK;
          PFIC_EnableIRQ(USB_IRQn);

          break;
        }
        }
        break;
      }
      case UIS_TOKEN_OUT | 0: // endpoint 0# OUT
      {
        len = usb_irq_len[i];
        if (len)
        {
          switch (SetupReqCode)
          {
          /* ���ô��� */
          case DEF_SET_LINE_CODING:
          {
            UINT32 set_bps;
            UINT8 data_bit;
            UINT8 stop_bit;
            UINT8 ver_bit;

            memcpy(&set_bps, Ep0Buffer, 4);
            stop_bit = Ep0Buffer[4];
            ver_bit = Ep0Buffer[5];
            data_bit = Ep0Buffer[6];

            terminal_connected = terminal_ctrl;

            Uart0Para.BaudRate = set_bps;
            Uart0Para.StopBits = stop_bit;
            Uart0Para.ParityType = ver_bit;
            Uart0Para.DataBits = data_bit;
            CDCSer0ParaChange = 1;

            PFIC_DisableIRQ(USB_IRQn);
            R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_ACK;
            PFIC_EnableIRQ(USB_IRQn);
            break;
          }
          default:
            PFIC_DisableIRQ(USB_IRQn);
            R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_NAK;
            PFIC_EnableIRQ(USB_IRQn);
            break;
          }
        }
        else
        {
          PFIC_DisableIRQ(USB_IRQn);
          R8_UEP0_CTRL = RB_UEP_R_TOG | RB_UEP_T_TOG | UEP_R_RES_NAK | UEP_T_RES_NAK;
          PFIC_EnableIRQ(USB_IRQn);
        }
        break;
      }
      default:
        break;
      }

      PFIC_DisableIRQ(USB_IRQn);
      usb_irq_flag[i] = 0;
      PFIC_EnableIRQ(USB_IRQn);
    }
  }

  if (R8_USB_INT_FG & RB_UIF_BUS_RST) // USB���߸�λ
  {
    R8_UEP0_CTRL = UEP_R_RES_NAK | UEP_T_RES_NAK;
    R8_UEP1_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;
    R8_UEP4_CTRL = UEP_T_RES_NAK;

    R8_USB_DEV_AD = 0x00;
    devinf.UsbAddress = 0;

    // Without this, an IN transfer in flight at the moment of the reset
    // never completes (the endpoint state that would set it is gone), and
    // usb_ep1_in_wait_ready() then burns its full ~50 ms timeout on every
    // subsequent usb_cdc_write() call.
    Ep1DataINFlag = 1;
    terminal_connected = false;

    R8_USB_INT_FG = RB_UIF_BUS_RST; // ���жϱ�־
  }
  else if (R8_USB_INT_FG & RB_UIF_SUSPEND) // USB���߹���/�������
  {
    if (R8_USB_MIS_ST & RB_UMS_SUSPEND) // ����
    {
      CDCSer0ParaChange = 1;

      Ep1DataINFlag = 0;
      Ep4DataINFlag = 0;

      Ep1DataOUTFlag = 0;
      Ep4DataOUTFlag = 0;

      terminal_connected = false;
    }
    else // ����
    {
      Ep1DataINFlag = 1;
      Ep4DataINFlag = 1;

      Ep1DataOUTFlag = 0;
      Ep4DataOUTFlag = 0;
    }

    R8_USB_INT_FG = RB_UIF_SUSPEND;
  }
}

/*******************************************************************************
* Function Name  : USBDevEPnINSetStatus
* Description    : �˵�״̬���ú���
*******************************************************************************/
void USBDevEPnINSetStatus(UINT8 ep_num, UINT8 type, UINT8 sta)
{
  UINT8 *p_UEPn_CTRL;

  p_UEPn_CTRL = (UINT8 *)(USB_BASE_ADDR + 0x22 + ep_num * 4);
  if (type == ENDP_TYPE_IN)
    *((PUINT8V)p_UEPn_CTRL) = (*((PUINT8V)p_UEPn_CTRL) & (~(0x03))) | sta;
  else
    *((PUINT8V)p_UEPn_CTRL) = (*((PUINT8V)p_UEPn_CTRL) & (~(0x03 << 2))) | (sta << 2);
}

/*******************************************************************************
 * Function Name  : USBParaInit
 * Description    : USB������ʼ��������ͱ�־
 *******************************************************************************/
void USBParaInit(void)
{
  Ep1DataINFlag = 1;
  Ep1DataOUTFlag = 0;
  Ep4DataINFlag = 1;
  Ep4DataOUTFlag = 0;
}

/*******************************************************************************
 * Function Name  : InitCDCDevice
 * Description    : ��ʼ��CDC�豸
 *******************************************************************************/
void InitCDCDevice(void)
{
  /* ��ʼ������ */
  USBParaInit();

  R8_USB_CTRL = 0x00; // ���趨ģʽ

  //  1.�˵���䣺
  //  �˵�0
  //  �˵�1��IN��OUT  �����ݽӿڣ�
  //  �˵�4��IN       ���ӿ�01��ϣ��ж��ϴ���

  R8_UEP4_1_MOD = RB_UEP4_TX_EN | RB_UEP1_TX_EN | RB_UEP1_RX_EN;

  R16_UEP0_DMA = (UINT16)(UINT32)&Ep0Buffer[0];
  R16_UEP1_DMA = (UINT16)(UINT32)&Ep1Buffer[0];

  /* �˵�0״̬��OUT--ACK IN--NAK */
  R8_UEP0_CTRL = UEP_R_RES_NAK | UEP_T_RES_NAK;

  /* �˵�1״̬��OUT--ACK IN--NAK �Զ���ת */
  R8_UEP1_CTRL = UEP_R_RES_ACK | UEP_T_RES_NAK;

  /* �˵�4״̬��IN--NAK �ֶ���ת */
  R8_UEP4_CTRL = UEP_T_RES_NAK;

  /* �豸��ַ */
  R8_USB_DEV_AD = 0x00;

  // ��ֹDP/DM��������s
  R8_UDEV_CTRL = RB_UD_PD_DIS;

  // ����USB�豸��DMA�����ж��ڼ��жϱ�־δ���ǰ�Զ�����NAK
  R8_USB_CTRL = RB_UC_DEV_PU_EN | RB_UC_INT_BUSY | RB_UC_DMA_EN;

  // ���жϱ�־
  R8_USB_INT_FG = 0xFF;

  // ����ͳһ��ѯ��
  R8_USB_INT_EN = RB_UIE_TRANSFER;
  PFIC_EnableIRQ(USB_IRQn);

  // ʹ��USB�˿�
  R8_UDEV_CTRL |= RB_UD_PORT_EN;

  devinf.UsbConfig = 0;
  devinf.UsbAddress = 0;
}

/*******************************************************************************
 * Function Name  : InitUSBDevPara
 * Description    : USB��صı�����ʼ��
 *******************************************************************************/
void InitUSBDevPara(void)
{
  UINT8 i;

  Uart0Para.BaudRate = 115200;
  Uart0Para.DataBits = HAL_UART_8_BITS_PER_CHAR;
  Uart0Para.ParityType = HAL_UART_NO_PARITY;
  Uart0Para.StopBits = HAL_UART_ONE_STOP_BIT;

  CDCSetSerIdx = 0;
  CDCSer0ParaChange = 0;

  for (i = 0; i < USB_IRQ_FLAG_NUM; i++)
  {
    usb_irq_flag[i] = 0;
  }
}

/*******************************************************************************
 * Function Name  : InitUSBDevice
 * Description    : ��ʼ��USB
 *******************************************************************************/
void InitUSBDevice(void)
{
  InitCDCDevice();
}

/* ͨѶ��� */
/*******************************************************************************
* Function Name  : usb_send_data
* Description    : �������ݴ���
*******************************************************************************/
UINT8 usb_send_data(const UINT8 *p_send_dat, UINT16 send_len)
{
  /* ֱ�ӷ������� */
  memcpy(&Ep1Buffer[MAX_PACKET_SIZE], p_send_dat, send_len);

  Ep1DataINFlag = 0; // busy: previous copy now in flight on EP1 IN
  R8_UEP1_T_LEN = (UINT8)send_len;
  PFIC_DisableIRQ(USB_IRQn);
  R8_UEP1_CTRL = R8_UEP1_CTRL & 0xfc; // IN_ACK
  PFIC_EnableIRQ(USB_IRQn);

  return send_len;
}

// EP1 IN completion is only observed once usb_cdc_task() drains the queued
// UIS_TOKEN_IN|1 event (it sets Ep1DataINFlag = 1 there); the fast ISR only
// re-arms the hardware toggle/NAK bits, it doesn't touch the flag. So wait
// for "free" here by repeatedly draining the task instead of just spinning.
// Bounded to ~50 ms per chunk (1000 * 50us) so a host that enumerated but
// stopped reading (e.g. terminal closed without dropping DTR) can't hang
// the REPL forever; same graceful-drop philosophy as the !terminal_connected
// early-out below.
#define EP1_IN_WAIT_ITERS 1000
static bool usb_ep1_in_wait_ready(void)
{
  for (int iters = 0; iters < EP1_IN_WAIT_ITERS; iters++) {
    if (Ep1DataINFlag) { // free: previous EP1 IN transfer completed
      return true;
    }
    usb_cdc_task();
    mDelayuS(50);
  }
  return false;
}

size_t usb_cdc_write(const char *buf, size_t len)
{
  size_t total = len;

  while (len) {
    size_t l = len;
    if (l > MAX_PACKET_SIZE) {
      l = MAX_PACKET_SIZE;
    }
    if (!terminal_connected) {
        return total - len;
    }
    if (!usb_ep1_in_wait_ready()) {
        return total - len; // host stopped reading EP1 IN; drop the rest
    }
    l = usb_send_data((const UINT8 *)buf, l);
    buf += l;
    len -= l;
  }
  return total;
}

void usb_cdc_init(void)
{
  InitUSBDevPara();
  InitUSBDevice();
  PFIC_EnableIRQ(USB_IRQn);
}
