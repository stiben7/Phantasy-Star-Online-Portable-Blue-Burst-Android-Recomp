// List every imported function with its library, calling convention, parameter count and
// signature as Ghidra knows it (from its Windows type archives).
// Args: outFile.  Output TSV: dll  name  callconv  nparams  signature  ncallers
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.address.Address;
import java.io.*;

public class ExportImports extends GhidraScript {
    @Override
    public void run() throws Exception {
        PrintWriter w = new PrintWriter(new FileWriter(getScriptArgs()[0]));
        FunctionManager fm = currentProgram.getFunctionManager();
        ReferenceManager rm = currentProgram.getReferenceManager();
        for (Function f : fm.getExternalFunctions()) {
            ExternalLocation loc = f.getExternalLocation();
            int refs = 0;
            for (Reference r : rm.getReferencesTo(f.getEntryPoint())) refs++;
            Address[] thunks = f.getFunctionThunkAddresses(true);
            if (thunks != null) for (Address thunk : thunks)
                for (Reference r : rm.getReferencesTo(thunk)) refs++;
            w.printf("%s\t%s\t%s\t%d\t%s\t%d%n", loc.getLibraryName(), f.getName(), f.getCallingConventionName(),
                     f.getParameterCount(), f.getSignature().getPrototypeString(), refs);
        }
        w.close();
    }
}
