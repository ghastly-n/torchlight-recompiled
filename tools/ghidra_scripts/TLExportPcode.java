// Exports raw P-code (Ghidra's CPU-neutral instruction semantics) for the named functions,
// in a simple line format for translation to C:
//   FUNC <entry> <mangled-name>
//   INS <address> <length> <assembly>
//   OP <MNEMONIC> <out|-> <in0> <in1> ...      varnode = space:offsethex:size
// Usage: -postScript TLExportPcode.java <outfile> <mangled-name> [<mangled-name> ...]
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.pcode.*;
import java.io.*;
import java.util.*;

public class TLExportPcode extends GhidraScript {
  private String vn(Varnode v) {
    if (v == null) return "-";
    return v.getAddress().getAddressSpace().getName() + ":" + Long.toHexString(v.getOffset()) + ":" + v.getSize();
  }
  @Override public void run() throws Exception {
    String[] a = getScriptArgs();
    Set<String> want = new HashSet<>(Arrays.asList(a).subList(1, a.length));
    boolean all = a.length == 2 && a[1].equals("ALL");
    boolean thunks = a.length == 2 && a[1].equals("THUNKS");
    Set<Long> addrs = new HashSet<>();
    if (a.length == 2 && a[1].startsWith("@@")) {
      for (String l : java.nio.file.Files.readAllLines(java.nio.file.Paths.get(a[1].substring(2))))
        if (!l.isBlank()) addrs.add(Long.parseLong(l.trim(), 16));
      want.clear();
    }
    if (a.length == 2 && a[1].startsWith("@") && !a[1].startsWith("@@")) want = new HashSet<>(java.nio.file.Files.readAllLines(java.nio.file.Paths.get(a[1].substring(1))));
    int found = 0;
    try (PrintWriter w = new PrintWriter(new FileWriter(a[0]))) {
      for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
        boolean byAddr = addrs.contains(f.getEntryPoint().getOffset());
        if (thunks && !f.isThunk()) continue;
        if (!all && !thunks && !byAddr && !want.contains(f.getName(true)) && !want.contains(f.getName())) continue;
        if (f.isExternal()) continue;
        found++;
        w.println("FUNC " + f.getEntryPoint() + " " + f.getName());
        InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
        while (it.hasNext()) {
          Instruction ins = it.next();
          w.println("INS " + ins.getAddress() + " " + ins.getLength() + " " + ins);
          if (ins.getFlowType().isComputed() && ins.getFlowType().isJump()) {
            StringBuilder t = new StringBuilder("TGT");
            for (ghidra.program.model.address.Address x : ins.getFlows()) t.append(" ").append(x);
            w.println(t);
          }
          for (PcodeOp op : ins.getPcode()) {
            StringBuilder sb = new StringBuilder("OP " + op.getMnemonic() + " " + vn(op.getOutput()));
            for (Varnode in : op.getInputs()) sb.append(" ").append(vn(in));
            w.println(sb);
          }
        }
      }
      // Register map so the C runtime can name registers.
      for (ghidra.program.model.lang.Register r : currentProgram.getLanguage().getRegisters())
        if (r.isBaseRegister() || r.getBitLength() <= 32)
          w.println("REG " + r.getName() + " " + Long.toHexString(r.getOffset()) + " " + r.getMinimumByteSize());
    }
    println("TL: exported P-code for " + found + " functions to " + a[0]);
  }
}
