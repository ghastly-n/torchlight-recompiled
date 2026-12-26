// Creates functions at the given hex addresses (one per line), e.g. static initializer entry points
// that auto-analysis folded into a neighbouring function.
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.app.cmd.function.CreateFunctionCmd;
import java.nio.file.*;
public class TLCreateFuncs extends GhidraScript {
  @Override public void run() throws Exception {
    int made = 0;
    for (String l : Files.readAllLines(Paths.get(getScriptArgs()[0]))) {
      if (l.isBlank()) continue;
      Address a = toAddr(Long.parseLong(l.trim(), 16));
      if (getFunctionAt(a) != null) continue;
      disassemble(a);
      CreateFunctionCmd cmd = new CreateFunctionCmd(a);
      if (cmd.applyTo(currentProgram, monitor)) made++;
      else println("TL: could not create function at " + a + ": " + cmd.getStatusMsg());
    }
    println("TL: created " + made + " functions");
  }
}
