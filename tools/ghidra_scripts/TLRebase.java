// Moves the program to a new image base (hex), so exported P-code uses run-time addresses.
import ghidra.app.script.GhidraScript;
public class TLRebase extends GhidraScript {
  @Override public void run() throws Exception {
    long base = Long.parseLong(getScriptArgs()[0], 16);
    currentProgram.setImageBase(toAddr(base), true);
    println("TL: image base now " + currentProgram.getImageBase());
  }
}
