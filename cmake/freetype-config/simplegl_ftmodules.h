/* Register only TrueType, its SFNT container, and grayscale rendering.
   No include guard: FreeType expands this module list more than once. */
FT_USE_MODULE(FT_Driver_ClassRec, tt_driver_class)
FT_USE_MODULE(FT_Module_Class, sfnt_module_class)
FT_USE_MODULE(FT_Renderer_Class, ft_smooth_renderer_class)
