package org.scholay.rimes.android;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;

/**
 * Where the browser comes back to after signing in, {@code xsime://sign-in}. Any page may open it:
 * the address goes to the sign-in that waits for one, which refuses every answer but its own.
 */
public final class SignInActivity extends Activity {
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        Uri address=getIntent()==null?null:getIntent().getData();
        if(state==null && address!=null && "xsime".equalsIgnoreCase(address.getScheme()) && "sign-in".equalsIgnoreCase(address.getHost())) {
            android.content.Context app=getApplicationContext();
            UserAccount.of(this).answer(address.toString(),() -> android.widget.Toast.makeText(app,SettingsActivity.chinese(app)?"登录没有完成，请再点一次“登录或注册”":"Not signed in yet. Tap “Sign in or register” once more.",android.widget.Toast.LENGTH_LONG).show());
        }
        // Back to the page the user left; the browser's tab over it goes.
        startActivity(new Intent(this,SetupActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK|Intent.FLAG_ACTIVITY_CLEAR_TOP|Intent.FLAG_ACTIVITY_SINGLE_TOP));
        finish();
    }
}
