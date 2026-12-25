Import("env")
env.Prepend(LIBPATH=[env.subst("$PROJECT_DIR/lib/wpa_dpp")])
