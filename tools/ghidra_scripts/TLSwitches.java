// Runs before the analysis. Tells Ghidra where every switch statement can go (tl/discover.py worked that out from
// the program file), and turns off the analysers that need Ghidra's native programs. The result is then the same on
// every computer, also where Ghidra has no native decompiler (Linux on ARM).
// Input lines: "<address of the jump> <address of its table> <entries> <case> <case> ..." (hex)
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.data.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.nio.file.*;
import java.util.*;
public class TLSwitches extends GhidraScript {
  @Override public void run() throws Exception {
    Map<String, String> opts = getCurrentAnalysisOptionsAndValues(currentProgram);
    for (String o : new String[] {"Decompiler Switch Analysis", "Decompiler Parameter ID", "Call Convention ID", "Demangler GNU"})
      if (opts.containsKey(o)) { setAnalysisOption(currentProgram, o, "false"); println("TL: analyser off: " + o); }
    int n = 0, bad = 0;
    List<String> lines = Files.readAllLines(Paths.get(getScriptArgs()[0]));
    for (String l : lines) {               // first mark the tables as data, so that nobody takes them for code
      String[] p = l.trim().split("\\s+");
      if (p.length < 4) continue;
      Address t = toAddr(Long.parseLong(p[1], 16)); int k = Integer.parseInt(p[2], 16);
      try { createData(t, new ArrayDataType(DWordDataType.dataType, k, 4)); }
      catch (Exception e) { println("TL: table at " + t + ": " + e.getMessage()); }
    }
    for (String l : lines) {
      String[] p = l.trim().split("\\s+");
      if (p.length < 4) continue;
      Address j = toAddr(Long.parseLong(p[0], 16));
      disassemble(j);
      Instruction ins = getInstructionAt(j);
      if (ins == null || !ins.getFlowType().isJump()) { println("TL: no jump at " + j); bad++; continue; }
      for (int i = 3; i < p.length; i++) {
        Address t = toAddr(Long.parseLong(p[i], 16));
        disassemble(t);
        currentProgram.getReferenceManager().addMemoryReference(j, t, RefType.COMPUTED_JUMP, SourceType.USER_DEFINED, 0);
      }
      n++;
    }
    println("TL: " + n + " switch tables set, " + bad + " not");
  }
}
