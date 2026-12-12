// Export raw (per-instruction) p-code for the recompiler.
// Args: outFile [funcEntry ...]   (no entries = every function)
//
// Line format:
//   R <name> <offset> <size>                      register (once, at the top)
//   U <index> <name>                              CALLOTHER user-op name
//   F <entry> <name>                              function start
//   B <start> <end>                               function body range (one per range)
//   I <addr> <len>                                instruction
//   P <opcode> <out|-> <in> <in> ...              p-code op of the last instruction
//   T <addr> <target> <target> ...                computed-flow targets (switch tables, call refs)
// Varnodes are space:offset:size with space one of r (register), u (unique), m (ram), c (const).
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import ghidra.program.model.pcode.*;
import ghidra.program.model.lang.*;
import ghidra.program.model.symbol.*;
import java.io.*;
import java.util.*;
import java.util.zip.GZIPOutputStream;

public class ExportPcode extends GhidraScript {
    String vn(Varnode v) {
        if (v == null) return "-";
        String s;
        if (v.isConstant()) s = "c";
        else if (v.isRegister()) s = "r";
        else if (v.isUnique()) s = "u";
        else if (v.getAddress().isMemoryAddress()) s = "m";
        else s = v.getAddress().getAddressSpace().getName();
        return s + ":" + Long.toHexString(v.getOffset()) + ":" + v.getSize();
    }

    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        OutputStream os = new FileOutputStream(a[0]);
        if (a[0].endsWith(".gz")) os = new GZIPOutputStream(os, 1 << 20);
        PrintWriter w = new PrintWriter(new BufferedWriter(new OutputStreamWriter(os), 1 << 20));
        Language lang = currentProgram.getLanguage();
        for (Register r : lang.getRegisters())
            if (r.getAddressSpace().isRegisterSpace())
                w.printf("R %s %x %d%n", r.getName(), r.getOffset(), r.getMinimumByteSize());
        for (int i = 0; i < lang.getNumberOfUserDefinedOpNames(); i++)
            w.printf("U %d %s%n", i, lang.getUserDefinedOpName(i));

        FunctionManager fm = currentProgram.getFunctionManager();
        Listing listing = currentProgram.getListing();
        List<Function> funcs = new ArrayList<>();
        if (a.length > 1) {
            for (int i = 1; i < a.length; i++) {
                Function f = fm.getFunctionAt(toAddr(a[i]));
                if (f == null) f = fm.getFunctionContaining(toAddr(a[i]));
                if (f != null) funcs.add(f); else printerr("no function at " + a[i]);
            }
        } else {
            for (Function f : fm.getFunctions(true)) funcs.add(f);
        }
        int n = 0;
        for (Function f : funcs) {
            if (f.isExternal() || f.isThunk() && f.getThunkedFunction(true).isExternal()) continue;
            w.printf("F %x %s%n", f.getEntryPoint().getOffset(), f.getName());
            for (AddressRange r : f.getBody())
                w.printf("B %x %x%n", r.getMinAddress().getOffset(), r.getMaxAddress().getOffset() + 1);
            InstructionIterator it = listing.getInstructions(f.getBody(), true);
            while (it.hasNext()) {
                Instruction ins = it.next();
                w.printf("I %x %d%n", ins.getAddress().getOffset(), ins.getLength());
                for (PcodeOp op : ins.getPcode()) {
                    StringBuilder sb = new StringBuilder("P ").append(op.getMnemonic()).append(' ').append(vn(op.getOutput()));
                    for (Varnode in : op.getInputs()) sb.append(' ').append(vn(in));
                    w.println(sb);
                }
                FlowType ft = ins.getFlowType();
                if (ft.isComputed() || ft.isCall() && ft.isComputed()) {
                    StringBuilder sb = new StringBuilder("T ").append(Long.toHexString(ins.getAddress().getOffset()));
                    for (Reference ref : ins.getReferencesFrom())
                        if (ref.getReferenceType().isFlow())
                            sb.append(' ').append(Long.toHexString(ref.getToAddress().getOffset()));
                    w.println(sb);
                }
            }
            if (++n % 1000 == 0) println("exported " + n + " functions");
            monitor.checkCancelled();
        }
        w.close();
        println("done: " + n + " functions");
    }
}
