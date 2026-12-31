# The library finds these by name.
-keep class org.scholay.xsime.service.ServiceCore { native <methods>; private static <methods>; }
-keep class org.scholay.xsime.service.HttpClient { *; }
-keep class org.scholay.xsime.service.HttpClient$Answer { native <methods>; }
-keep interface org.scholay.xsime.service.HttpClient$Exchange { *; }
-keep interface org.scholay.xsime.service.ServiceCore$* { *; }
