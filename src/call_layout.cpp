// call_layout.cpp -- see call_layout.hpp.
#include "call_layout.hpp"

namespace ember {

namespace {

// Same predicates as thin_interp.cpp's (and thin_emit_arm64.cpp's).
bool byvalue_struct(const Type* t) {
    return t && t->prim == Prim::Void && !t->struct_name.empty() && !t->is_slice &&
           !t->is_lambda && !t->is_fn_handle && t->array_len == 0;
}
bool registered_struct(const Type* t, const StructLayoutTable* structs) {
    return byvalue_struct(t) && structs && structs->count(t->struct_name) != 0;
}
int64_t value_bytes(const Type* t, const StructLayoutTable* structs) {
    if (!t) return 8;
    if (t->is_slice || t->is_lambda) return 16;
    if (t->array_len > 0)
        return int64_t(t->array_len) * value_bytes(t->elem.get(), structs);
    if (byvalue_struct(t) && structs) {
        auto it = structs->find(t->struct_name);
        if (it != structs->end()) return it->second.size;
    }
    switch (t->prim) {
    case Prim::Bool: case Prim::I8: case Prim::U8: return 1;
    case Prim::I16: case Prim::U16: return 2;
    case Prim::I32: case Prim::U32: case Prim::F32: return 4;
    default: return 8;
    }
}

// A canonical spelling of a type such that two types spell alike exactly when
// Type::same says they are the same (types.cpp). Not for display.
void type_key(std::string& out, const Type* t) {
    if (!t) { out += "?"; return; }
    if (t->is_lambda) {
        out += "L(";
        if (t->has_recorded_sig) {
            for (const auto& p : t->recorded_params) { type_key(out, p.get()); out += ","; }
            out += ")>";
            type_key(out, t->recorded_ret.get());
            out += ";";
        } else {
            out += ")nosig;";
        }
        return;
    }
    if (t->is_gc_ref) {
        out += "G(";
        type_key(out, t->elem.get());
        out += ");";
        return;
    }
    out += "T";
    out += std::to_string(int(t->prim));
    out += "|" + t->struct_name + "|" + t->enum_name;
    out += t->is_slice ? "|s" : "|-";
    out += t->list_ref ? "l" : "-";
    out += "|" + std::to_string(t->array_len);
    out += "|e(";
    if (t->elem) type_key(out, t->elem.get()); else out += "-";
    out += ")";
    out += t->is_fn_handle ? "|F" : "|-";
    if (t->is_fn_handle) {
        out += t->has_recorded_sig ? "r" : "b";
        if (t->has_recorded_sig) {
            out += t->is_cross_module_handle ? "x" : "i";
            out += "(";
            for (const auto& p : t->recorded_params) { type_key(out, p.get()); out += ","; }
            out += ")>";
            if (t->recorded_ret) type_key(out, t->recorded_ret.get()); else out += "-";
        }
    }
    out += ";";
}

// One call word, as the interpreter classifies it.
void word(std::string& k, char kind, const Type* t, const StructLayoutTable* structs) {
    k += kind;
    if (kind == 'P') {            // slice element identity
        type_key(k, t);
    } else if (kind == 'A') {     // aggregate identity and size
        if (!t) { k += "?"; return; }
        type_key(k, t);
        k += "#" + std::to_string(value_bytes(t, structs));
    }
    k += ' ';
}

void param_words(std::string& k, const Type* pt, const StructLayoutTable* structs) {
    if (registered_struct(pt, structs) || (pt && pt->array_len > 0)) {
        word(k, 'A', pt, structs);
    } else if (pt && pt->is_slice) {
        word(k, 'P', pt, structs); word(k, 'N', pt, structs);
    } else if (pt && pt->is_lambda) {
        word(k, 'M', pt, structs); word(k, 'E', pt, structs);
    } else if (pt && pt->is_float()) {
        word(k, pt->prim == Prim::F32 ? 'f' : 'd', pt, structs);
    } else {
        word(k, 'i', pt, structs);
    }
}

}  // namespace

uint32_t FnLayoutTable::intern(const std::string& key) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = ids_.find(key);
    if (it != ids_.end()) return it->second;
    if (frozen_) return next_;   // no slot's number: those are all below
    const uint32_t id = next_++;
    ids_.emplace(key, id);
    return id;
}

void FnLayoutTable::freeze() {
    std::lock_guard<std::mutex> lock(mu_);
    frozen_ = true;
}

std::string FnLayoutTable::callee_layout_key(const ThinFunction& callee, const StructLayoutTable* structs) {
    std::string k;
    for (const auto& p : callee.frame.params)
        if (p.ty) param_words(k, p.ty, structs);
    k += "|R";
    const Type* cr = callee.ret_type;
    if (callee.frame.returns_struct_by_ptr) {
        k += "S";
        k += "=";
        type_key(k, cr);
        k += "#" + std::to_string(value_bytes(cr, structs));
    } else {
        const bool b_agg = registered_struct(cr, structs) || (cr && cr->array_len > 0);
        if (b_agg) return "!callee-agg-return";   // no call site returns this shape: never matches
        k += "n";
        k += (cr && cr->is_slice) ? "s" : "-";
        k += (cr && cr->is_lambda) ? "l" : "-";
        if (cr && cr->is_slice) type_key(k, cr);
    }
    // Lambda body (hidden __env first param)?
    bool lam = false;
    for (const auto& p : callee.frame.params) {
        if (p.ty == nullptr) continue;
        lam = p.name == "__env";
        break;
    }
    k += lam ? "|lambda" : "|plain";
    return k;
}

std::string FnLayoutTable::call_layout_key(const ThinInstr& in, bool caller_lambda,
                                           const StructLayoutTable* structs) {
    std::string k;
    const bool ret_struct = registered_struct(in.ret_type, structs) ||
                            (in.ret_type && in.ret_type->array_len > 0);
    for (size_t i = ret_struct ? 1 : 0; i < in.args.size(); ++i) {
        const VReg v = in.args[i];
        const Type* ty = i < in.arg_types.size() ? in.arg_types[i] : nullptr;
        const int32_t afo = i < in.arg_frame_offs.size() ? in.arg_frame_offs[i] : -1;
        if (v == 0 && afo != -1) { word(k, 'A', ty, structs); continue; }
        if (ty && (ty->is_slice || ty->is_lambda)) {
            if (ty->is_slice) { word(k, 'P', ty, structs); word(k, 'N', ty, structs); }
            else              { word(k, 'M', ty, structs); word(k, 'E', ty, structs); }
            ++i;   // the length VReg is the next args[] entry
            continue;
        }
        if (ty && ty->is_float()) { word(k, ty->prim == Prim::F32 ? 'f' : 'd', ty, structs); continue; }
        word(k, 'i', ty, structs);
    }
    k += "|R";
    const Type* cr = in.ret_type;
    if (ret_struct) {
        k += "S=";
        type_key(k, cr);
        k += "#" + std::to_string(value_bytes(cr, structs));
    } else {
        k += "n";
        k += (cr && cr->is_slice) ? "s" : "-";
        k += (cr && cr->is_lambda) ? "l" : "-";
        if (cr && cr->is_slice) type_key(k, cr);
    }
    if (in.op == ThinOp::CallIndirect) k += caller_lambda ? "|lambda" : "|plain";
    else k += "|plain";
    return k;
}

}  // namespace ember
