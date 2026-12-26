#ifndef GCL_VALUE_TYPES_H
#define GCL_VALUE_TYPES_H
int unsigned_mirror_digits_fit(const char *lex, const char *decl_type);
double truncate_to_declared_type(double value, const char *decl_type);
int decl_type_size(const char *decl_type);
#endif
