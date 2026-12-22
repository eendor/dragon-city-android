# Hand edits in the generated code

The C code recompiled from the game (`build/recomp_c`) is not in this repository. Two edits were made to it by hand, and the regression suite checks for both.

## `abc0_methods_0.c`: register the sprite sheet dictionary
```c
	_tf.op_index = 1018;
	{ static Avm2FindCache __fc; stk[sp++] = avm2_object_value(avm2_op_findpropstrict_ic(act, lscope, scope_n, 34, 1, 1, &__fc)); }
	// 1019: ConstructProp mn[34] flash.utils::Dictionary, args=0
	_tf.op_index = 1019;
	sp -= 1; stk[sp] = avm2_op_constructprop(act, stk[sp], 34, &stk[sp + 1], 0); sp++;
	{
		extern void dc_swf_register_sheet_dictionary(Avm2Value dict_val);
		dc_swf_register_sheet_dictionary(stk[sp - 1]);
	}
	// 1020: InitProperty mn[712] sheetDictionary
	_tf.op_index = 1020;
```

## `abc0_methods_15.c`, method 4394 (`JSON.encode`): use the native encoder
```c
	{
		extern Avm2Value avm2_json_stringify_native(Avm2Activation* act);
		if (act->argc >= 1)
		{
			Avm2TryFrame jtf;
			avm2_try_push_catch_all_silent(act->ctx, &jtf);
			if (setjmp(jtf.jb) == 0)
			{
				Avm2Value res = avm2_json_stringify_native(act);
				avm2_try_pop_frame(&jtf);
				return avm2_coerce_verify_return(act, 4394, res);
			}
			avm2_try_pop_frame(&jtf);
		}
	}
```
