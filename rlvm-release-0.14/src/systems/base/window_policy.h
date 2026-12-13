#pragma once

// Gameexe defaults and script overrides are local to the running machine.
struct WindowPolicy {
  bool waip_close = true;
  bool grpcom_close = true;

  bool sel_close = true;
  bool sel_clear = true;

  // Sel 3/13 set RealLive's keep-window flag. Sel 2 does not.
  bool CloseOnButtonExit(int opcode) const { return sel_close && opcode == 2; }

  void Set(int opcode) {
    switch (opcode) {
      case 210: waip_close = true; break;
      case 211: waip_close = false; break;
      case 215: grpcom_close = true; break;
      case 216: grpcom_close = false; break;
      case 226: sel_close = true; break;
      case 227: sel_close = false; break;
      case 230: sel_clear = true; break;
      case 231: sel_clear = false; break;
    }
  }

  // Grp and Rec share implementations. Check the outer command only,
  // so loads performed internally by an Open do not close the window.
  bool CloseBefore(int opcode) const {
    switch (opcode) {
      case 50: case 51: case 70: case 71: case 1050: case 1051:
      case 100: case 101: case 1100: case 1101:
      case 201: case 1201:
        return grpcom_close;
      default: return false;
    }
  }

  bool CloseAfter(int opcode) const {
    return waip_close && ((opcode >= 72 && opcode <= 77) ||
                          (opcode >= 1052 && opcode <= 1057));
  }
};
