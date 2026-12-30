"""Execute unmodified LaurelTouch.c logic under GCC/Clang sanitizers with simulated GENI I2C + FT3518."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class LaurelTouchTests(unittest.TestCase):
    def test_geni_i2c_ft3518_protocol_debounce_and_exit(self):
        source = (ROOT / 'GPLDrivers/Drivers/LaurelTouchDxe/LaurelTouch.c').read_text()
        impl = source[source.index('#define GCC_BASE'):source.index('typedef struct {\n  VENDOR_DEVICE_PATH')]
        harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint8_t UINT8, BOOLEAN;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef size_t UINTN, EFI_TPL;
typedef int EFI_STATUS;
typedef void VOID;
typedef void *EFI_EVENT;
#define CONST const
#define STATIC static
#define EFIAPI
#define TRUE 1
#define FALSE 0
#define MAX_UINT32 0xFFFFFFFFU
#define EFI_SUCCESS 0
#define EFI_INVALID_PARAMETER -2
#define EFI_UNSUPPORTED -3
#define EFI_NOT_READY -6
#define EFI_DEVICE_ERROR -7
#define EFI_TIMEOUT -18
#define EFI_ERROR(s) ((s) < 0)
#define TPL_NOTIFY 16
#define EFI_ABSP_TouchActive 0x00000001U
#define TimerCancel 0
#define DEBUG(x) do {} while(0)

typedef struct {
  UINT64 AbsoluteMinX, AbsoluteMinY, AbsoluteMinZ;
  UINT64 AbsoluteMaxX, AbsoluteMaxY, AbsoluteMaxZ;
  UINT32 Attributes;
} EFI_ABSOLUTE_POINTER_MODE;
typedef struct {
  UINT64 CurrentX, CurrentY, CurrentZ;
  UINT32 ActiveButtons;
} EFI_ABSOLUTE_POINTER_STATE;
typedef struct _ABSP EFI_ABSOLUTE_POINTER_PROTOCOL;
struct _ABSP {
  EFI_STATUS (*Reset)(EFI_ABSOLUTE_POINTER_PROTOCOL *, BOOLEAN);
  EFI_STATUS (*GetState)(EFI_ABSOLUTE_POINTER_PROTOCOL *, EFI_ABSOLUTE_POINTER_STATE *);
  EFI_EVENT WaitForInput;
  EFI_ABSOLUTE_POINTER_MODE *Mode;
};

static unsigned signals, cancels, aborts, raises, restores, timer_cancels, rcgr_writes;
static UINT32 clk_vote, clk_halt_stuck, clk_dfsr = 0, clk_cfg_rcgr = 0, clk_cmd_rcgr = 0;
static UINT32 fw_rev = (3U << 8) | 0x10U, if_disable = 0;
static UINT32 geni_status = 0, geni_irq_en = 0, last_m_cmd = 0, last_tx_reg = 0;
static UINT32 tx_len = 0, rx_len = 0, i2c_err_mode = 0;
static UINT8 ft_chip_id = 0x8DU;
static UINT8 ft_pkt[7];
static UINT32 rx_fifo[16];
static unsigned rx_words = 0, rx_pos = 0;
static UINT32 tlmm_ctl_6, tlmm_ctl_7, tlmm_ctl_83, tlmm_io_83, tlmm_ctl_87, tlmm_io_87, tlmm_ctl_88;
static UINT32 m_irq_stat = 0;

static EFI_STATUS signal_ev(EFI_EVENT e) { (void)e; signals++; return 0; }
static EFI_TPL raise_tpl(EFI_TPL t) { (void)t; raises++; return 4; }
static void restore_tpl(EFI_TPL t) { (void)t; restores++; }
static EFI_STATUS set_timer(EFI_EVENT e, int ty, UINT64 trig) {
  (void)e; (void)trig; if (ty == TimerCancel) timer_cancels++; return 0;
}
static struct {
  EFI_STATUS (*SignalEvent)(EFI_EVENT);
  EFI_TPL (*RaiseTPL)(EFI_TPL);
  void (*RestoreTPL)(EFI_TPL);
  EFI_STATUS (*SetTimer)(EFI_EVENT, int, UINT64);
} services = {signal_ev, raise_tpl, restore_tpl, set_timer}, *gBS = &services;

static void load_rx_bytes(const UINT8 *buf, UINTN len) {
  rx_words = 0; rx_pos = 0;
  for (UINTN i = 0; i < len; i += 4) {
    UINT32 w = 0;
    for (UINTN b = 0; b < 4 && (i + b) < len; b++) w |= ((UINT32)buf[i + b]) << (8 * b);
    rx_fifo[rx_words++] = w;
  }
}

static UINT32 MmioRead32(UINTN addr) {
  if (addr == 0x0147900CU) return clk_vote;
  if (addr == 0x0141F3BCU) return clk_dfsr;
  if (addr == 0x0141F3ACU) return clk_cfg_rcgr;
  if (addr == 0x0141F3A8U) return clk_cmd_rcgr;
  if (addr == 0x0141F004U || addr == 0x0141F008U || addr == 0x0141F00CU ||
      addr == 0x0141F014U || addr == 0x0141F3A4U) {
    if (clk_halt_stuck) return 1U << 31;
    return ((clk_vote & 0x13C0U) == 0x13C0U) ? 0U : (1U << 31);
  }
  if (addr == 0x04A88068U) return fw_rev;
  if (addr == 0x04A88064U) return if_disable;
  if (addr == 0x04A88040U) return geni_status;
  if (addr == 0x04A88610U) return m_irq_stat;
  if (addr == 0x04A88804U) return (rx_pos < rx_words) ? (rx_words - rx_pos) : 0U;
  if (addr == 0x04A88780U) { assert(rx_pos < rx_words); return rx_fifo[rx_pos++]; }
  return 0;
}

static void MmioWrite32(UINTN addr, UINT32 val) {
  if (addr == 0x0147900CU) { clk_vote = val; return; }
  if (addr == 0x0141F3ACU) { clk_cfg_rcgr = val; rcgr_writes++; return; }
  if (addr == 0x0141F3A8U) { clk_cmd_rcgr = (clk_dfsr & 1U) ? 1U : 0U; rcgr_writes++; return; }
  if (addr == 0x00506000U) { tlmm_ctl_6 = val; return; }
  if (addr == 0x00507000U) { tlmm_ctl_7 = val; return; }
  if (addr == 0x00953000U) { tlmm_ctl_83 = val; return; }
  if (addr == 0x00953004U) { tlmm_io_83 = val; return; }
  if (addr == 0x00557000U) { tlmm_ctl_87 = val; return; }
  if (addr == 0x00557004U) { tlmm_io_87 = val; return; }
  if (addr == 0x00558000U) { tlmm_ctl_88 = val; return; }
  if (addr == 0x04A8826CU) { tx_len = val; return; }
  if (addr == 0x04A88270U) { rx_len = val; return; }
  if (addr == 0x04A88614U) { geni_irq_en = val; return; }
  if (addr == 0x04A88618U) { m_irq_stat &= ~val; return; }
  if (addr == 0x04A88604U) {
    if (val & 4U) { cancels++; m_irq_stat |= (1U << 4); geni_status = 0; }
    if (val & 2U) { aborts++; m_irq_stat |= (1U << 5); geni_status = 0; }
    return;
  }
  if (addr == 0x04A88600U) {
    last_m_cmd = val;
    if (i2c_err_mode == 1) { m_irq_stat = (1U << 10); return; }
    if (i2c_err_mode == 2) { m_irq_stat = 0; return; }
    UINT32 op = val >> 27;
    if (op == 2U) {
      if (last_tx_reg == 0xA3U) load_rx_bytes(&ft_chip_id, 1);
      else if (last_tx_reg == 0x02U) load_rx_bytes(ft_pkt, 7);
      m_irq_stat = 1U;
    }
    return;
  }
  if (addr == 0x04A88700U) {
    last_tx_reg = val & 0xFFU;
    if (i2c_err_mode == 0) m_irq_stat = 1U;
    return;
  }
}

static void MicroSecondDelay(UINTN us) { (void)us; }
''' + impl + r'''
int main(void) {
  EFI_ABSOLUTE_POINTER_STATE st;
  UINT8 id = 0;
  int dummy_timer = 1;
  mTimer = &dummy_timer;
  (void)mExit;

  // Blocker 1 regression: DFS-enabled RCG must NOT touch CFG_RCGR/CMD_RCGR
  clk_dfsr = 1U; clk_cfg_rcgr = 0x2000U; rcgr_writes = 0;
  assert(EnableGeniClocks() == EFI_SUCCESS);
  assert(rcgr_writes == 0 && (clk_vote & GCC_QUP0_VOTE_MASK) == GCC_QUP0_VOTE_MASK);

  // Blocker 1 regression: non-DFS MND MODE bits (0x2000) must be cleared to 0
  clk_dfsr = 0U; clk_cfg_rcgr = 0x2000U; rcgr_writes = 0;
  assert(EnableGeniClocks() == EFI_SUCCESS);
  assert(rcgr_writes == 2 && clk_cfg_rcgr == 0U);

  // Clock halt timeout rejected
  clk_halt_stuck = 1;
  assert(EnableGeniClocks() == EFI_TIMEOUT);
  clk_halt_stuck = 0;

  // Blocker 2 & 3 regression: wrong proto rejected; stale RX FIFO drained on init; poll-only IRQ mask
  fw_rev = (2U << 8);
  assert(GeniInitI2c() == EFI_UNSUPPORTED);
  fw_rev = (3U << 8);
  if_disable = 1;
  assert(GeniInitI2c() == EFI_UNSUPPORTED);
  if_disable = 0;
  rx_fifo[0] = 0xDEADBEEFU; rx_words = 1; rx_pos = 0;
  assert(GeniInitI2c() == EFI_SUCCESS);
  assert(rx_pos == rx_words); // stale RX word drained
  assert(geni_irq_en == SE_I2C_POLL_IRQ_MASK && (geni_irq_en & (1U << 30)) == 0);

  ConfigurePinsAndPowerOn();
  assert(tlmm_ctl_6 == 4U && tlmm_ctl_7 == 4U);
  assert(tlmm_ctl_83 == (1U << 9) && tlmm_io_83 == 2U);
  assert(tlmm_io_87 == 2U);

  assert(GeniI2cReadReg(0x38, 0xA3, &id, 1) == EFI_SUCCESS && id == 0x8DU);
  assert((last_m_cmd & (0x7FU << 9)) == (0x38U << 9));

  // Blocker 3 regression: stale RX FIFO drained after GeniCancelAbort()
  rx_fifo[0] = 0xCAFEBABEU; rx_words = 1; rx_pos = 0;
  GeniCancelAbort();
  assert(rx_pos == rx_words);

  assert(mMode.AbsoluteMaxX == 720 && mMode.AbsoluteMaxY == 1560);
  assert(TouchReset(&mAbsPtr, FALSE) == EFI_SUCCESS);
  assert(GeniI2cReadReg(0x38, 0x02, NULL, 7) == EFI_INVALID_PARAMETER);
  assert(GeniI2cReadReg(0x38, 0x02, ft_pkt, 0) == EFI_INVALID_PARAMETER);
  assert(GeniI2cReadReg(0x38, 0x02, ft_pkt, 65) == EFI_INVALID_PARAMETER);
  assert(TouchGetState(&mAbsPtr, NULL) == EFI_INVALID_PARAMETER);
  assert(TouchGetState(&mAbsPtr, &st) == EFI_NOT_READY);

  // Press at (360, 500) -> PR with ActiveButtons=1
  ft_pkt[0] = 1; ft_pkt[1] = 0x01; ft_pkt[2] = 0x68; ft_pkt[3] = 0x01; ft_pkt[4] = 0xF4; ft_pkt[5] = 0x20; ft_pkt[6] = 0;
  TouchPoll(NULL, NULL);
  { unsigned prev_sig = signals; WaitForTouch(NULL, NULL); assert(signals == prev_sig + 1); }
  assert(TouchGetState(&mAbsPtr, &st) == EFI_SUCCESS);
  assert(st.CurrentX == 360 && st.CurrentY == 500 && st.ActiveButtons == EFI_ABSP_TouchActive);
  // Drag while held (Event=2 CONTACT) -> continuous updated (X, Y) for LVGL scroll!
  ft_pkt[1] = 0x81; ft_pkt[4] = 0x90; // Y = 0x190 = 400
  TouchPoll(NULL, NULL);
  assert(TouchGetState(&mAbsPtr, &st) == EFI_SUCCESS);
  assert(st.CurrentX == 360 && st.CurrentY == 400 && st.ActiveButtons == EFI_ABSP_TouchActive);
  // Stationary hold still reports pressed state
  assert(TouchGetState(&mAbsPtr, &st) == EFI_SUCCESS && st.ActiveButtons == EFI_ABSP_TouchActive);

  // Release debounce (needs 2 consecutive release polls -> ActiveButtons=0 then EFI_NOT_READY)
  ft_pkt[0] = 0;
  TouchPoll(NULL, NULL); // 1 release poll -> still pressed
  assert(TouchGetState(&mAbsPtr, &st) == EFI_SUCCESS && st.ActiveButtons == EFI_ABSP_TouchActive);
  TouchPoll(NULL, NULL); // 2nd release poll -> released!
  assert(TouchGetState(&mAbsPtr, &st) == EFI_SUCCESS && st.ActiveButtons == 0);
  assert(TouchGetState(&mAbsPtr, &st) == EFI_NOT_READY);

  // Out-of-bounds coordinates rejected cleanly
  ft_pkt[0] = 1; ft_pkt[1] = 0x0F; ft_pkt[2] = 0xFF;
  TouchPoll(NULL, NULL);
  assert(TouchGetState(&mAbsPtr, &st) == EFI_NOT_READY);

  // Warning 1 & Blocker 2 regression: 12 consecutive errors stop polling, cancel timer, and quiesce IRQs
  i2c_err_mode = 1;
  for (int i = 0; i < 12; i++) TouchPoll(NULL, NULL);
  assert(mStopped == TRUE && cancels >= 12 && timer_cancels == 1 && geni_irq_en == 0U);

  mStopped = FALSE; i2c_err_mode = 0; geni_status = 1; geni_irq_en = SE_I2C_POLL_IRQ_MASK;
  TouchExitBootServices(NULL, NULL);
  assert(mStopped == TRUE && geni_irq_en == 0U && geni_status == 0U);
  assert(raises == restores);
  return 0;
}
'''
        with tempfile.TemporaryDirectory() as d:
            src = Path(d) / 'touch_test.c'
            exe = Path(d) / 'touch_test'
            src.write_text(harness)
            for cc in ('gcc', 'clang'):
                if not shutil.which(cc):
                    continue
                subprocess.run([cc, '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                                str(src), '-o', str(exe)], check=True)
                subprocess.run([str(exe)], check=True)
