#include "ui.h"
#include "config.h"
#include "recog.h"
#include "link.h"
#include "audio.h"
#include "store.h"
#include "settings.h"
#include <U8g2lib.h>
#include <Wire.h>

#ifdef OLED_SH1106
static U8G2_SH1106_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
#else
static U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
#endif

static uint32_t gLast = 0;
static uint32_t gBootMs = 0;

void uiBegin() {
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);
  u8g2.setI2CAddress(OLED_I2C_ADDR << 1);
  u8g2.begin();
  gBootMs = millis();
}

void uiMessage(const char* l1, const char* l2) {
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_helvB10_tr);
  u8g2.drawStr((128 - u8g2.getStrWidth("SignGloves")) / 2, 16, "SignGloves");
  u8g2.setFont(u8g2_font_6x10_tr);
  u8g2.drawStr((128 - u8g2.getStrWidth(l1)) / 2, 40, l1);
  u8g2.drawStr((128 - u8g2.getStrWidth(l2)) / 2, 54, l2);
  u8g2.sendBuffer();
}

static void centered(const char* s, int y, const uint8_t* const* fonts, int nFonts) {
  for (int i = 0; i < nFonts; i++) {
    u8g2.setFont(fonts[i]);
    if (u8g2.getStrWidth(s) <= 126 || i == nFonts - 1) break;
  }
  int w = u8g2.getStrWidth(s);
  u8g2.drawStr(max(0, (128 - w) / 2), y, s);
}

static void bigText(const char* s, int baseline) {
  static const uint8_t* const F[] = {u8g2_font_logisoso28_tr, u8g2_font_logisoso20_tr, u8g2_font_helvB14_tr,
                                     u8g2_font_helvB10_tr, u8g2_font_6x10_tr};
  centered(s, baseline, F, 5);
}

static void statusBar(const RecogSnap& s) {
  u8g2.setFont(u8g2_font_5x7_tr);
  u8g2.drawStr(0, 7, "L");
  if (s.alive[0]) u8g2.drawDisc(10, 4, 3); else u8g2.drawCircle(10, 4, 3);
  u8g2.drawStr(18, 7, "R");
  if (s.alive[1]) u8g2.drawDisc(28, 4, 3); else u8g2.drawCircle(28, 4, 3);
  String r;
  if (linkStaConnected()) r += "WiFi ";
  if (sdOk()) r += "SD ";
  if (audioBusy()) r += ">))";
  u8g2.drawStr(128 - u8g2.getStrWidth(r.c_str()), 7, r.c_str());
  u8g2.drawHLine(0, 10, 128);
}

static void tail(const String& s, int y) {      // last ~21 chars of a string, 6x10 font
  u8g2.setFont(u8g2_font_6x10_tr);
  String t = s;
  if (t.length() > 21) t = t.substring(t.length() - 21);
  u8g2.drawStr(0, y, t.c_str());
}

void uiTick() {
  uint32_t now = millis();
  if (now - gLast < 120) return;
  gLast = now;
  RecogSnap s;
  recogGetSnap(s);
  char buf[48];
  u8g2.clearBuffer();
  statusBar(s);

  if (s.calActive) {
    u8g2.setFont(u8g2_font_helvB10_tr);
    u8g2.drawStr(4, 28, "Calibrating");
    u8g2.setFont(u8g2_font_6x10_tr);
    u8g2.drawStr(4, 42, "Bend ALL fingers fully,");
    u8g2.drawStr(4, 53, "then straighten them");
    snprintf(buf, sizeof buf, "%.0fs", s.calLeft + 0.5f);
    u8g2.drawStr(110, 28, buf);
  } else if (s.recState) {
    u8g2.setFont(u8g2_font_6x10_tr);
    snprintf(buf, sizeof buf, s.recState == 1 ? "Get ready: %s" : "RECORDING: %s", s.recLabel);
    u8g2.drawStr(0, 24, buf);
    bigText(s.recState == 1 ? String((int)(s.recLeft + 0.99f)).c_str() : "REC", 54);
  } else if (s.trainState == 1) {
    u8g2.setFont(u8g2_font_helvB10_tr);
    u8g2.drawStr(4, 28, "Training...");
    u8g2.setFont(u8g2_font_6x10_tr);
    snprintf(buf, sizeof buf, "epoch %d/%d  loss %.2f", s.tEpoch, s.tEpochs, s.tLoss);
    u8g2.drawStr(4, 42, buf);
    int w = s.tEpochs ? (120 * s.tEpoch) / s.tEpochs : 0;
    u8g2.drawFrame(4, 48, 120, 8);
    u8g2.drawBox(4, 48, w, 8);
  } else if (!s.alive[0] && !s.alive[1]) {
    u8g2.setFont(u8g2_font_helvB10_tr);
    u8g2.drawStr(8, 28, "Waiting for gloves");
    u8g2.setFont(u8g2_font_6x10_tr);
    u8g2.drawStr(4, 44, "Switch them on");
    String ip = linkStaConnected() ? linkStaIp() : String("AP ") + SG_AP_SSID;
    u8g2.drawStr(4, 58, ip.c_str());
  } else if (!s.modelLoaded) {
    u8g2.setFont(u8g2_font_helvB10_tr);
    u8g2.drawStr(10, 28, "No model yet");
    u8g2.setFont(u8g2_font_6x10_tr);
    u8g2.drawStr(4, 42, "Open in a browser:");
    String ip = linkStaConnected() ? linkStaIp() : linkApIp();
    u8g2.drawStr(4, 56, ip.c_str());
  } else {
    bool recent = s.lastSign[0] && (now - s.lastSignMs < 3500);
    if (recent) {
      bigText(s.lastSign, 46);
    } else {
      u8g2.setFont(u8g2_font_6x10_tr);
      const char* hint = s.conf >= gCfg.minConf && s.label[0] ? s.label : "...";
      u8g2.drawStr(4, 24, hint[0] == '_' ? "(rest)" : "sign now");
      if (s.label[0]) {
        snprintf(buf, sizeof buf, "%s %d%%", s.label, (int)(s.conf * 100));
        bigText(buf, 46);
      }
    }
    u8g2.drawFrame(0, 50, 128, 3);
    u8g2.drawBox(0, 50, (int)(128 * constrain(s.conf, 0.0f, 1.0f)), 3);
    tail(recogSentence(), 63);
  }
  if (now - gBootMs < 8000 && !s.recState) {         // briefly show where the web UI lives
    u8g2.setFont(u8g2_font_5x7_tr);
    String ip = linkStaConnected() ? linkStaIp() : linkApIp();
    u8g2.drawStr(0, 63, ("http://" + ip).c_str());
  }
  u8g2.sendBuffer();
}
