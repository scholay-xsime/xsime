// The pages of a server of one's own: signing in, letting the app in, and the
// account. Everything they show comes from this server's own routes.
(() => {
  'use strict';
  // The browser's language, unless the address says `?lang=zh` or `?lang=en`.
  const chinese = (new URLSearchParams(location.search).get('lang') || navigator.language || 'zh').toLowerCase().startsWith('zh');
  const say = (zh, en) => (chinese ? zh : en);
  const $ = (id) => document.getElementById(id);
  const show = (id, yes = true) => { const element = $(id); if (element) element.hidden = !yes; };

  document.documentElement.lang = chinese ? 'zh-CN' : 'en';
  for (const element of document.querySelectorAll('[data-zh]')) element.textContent = say(element.dataset.zh, element.dataset.en);

  const refusals = {
    account_wrong_credentials: ['邮箱或密码不正确。', 'The address or the password is not correct.'],
    account_wrong_password: ['密码不正确。', 'The password is not correct.'],
    account_invalid_email: ['这不是一个邮箱地址。', 'This is not an e-mail address.'],
    account_weak_password: ['密码至少要 8 位。', 'The password needs at least 8 characters.'],
    account_email_taken: ['这个邮箱已经注册过了，请直接登录。', 'This address has an account already. Sign in instead.'],
    account_registration_closed: ['这台服务器不接受新账号。', 'This server takes no new accounts.'],
    account_registration_code: ['注册码不正确。', 'The registration code is not correct.'],
    account_rate_limited: ['试得太多了，请过一会儿再试。', 'Too many attempts. Try again later.'],
    account_page_expired: ['页面放得太久了，请刷新后再试。', 'This page is out of date. Reload it and try again.'],
    account_client_unknown: ['这个登录链接不完整。请回到犀术IME，重新点“登录”。', 'This sign-in link is not complete. Go back to XSIME and sign in again.'],
    account_invalid_request: ['这个登录链接不完整。请回到犀术IME，重新点“登录”。', 'This sign-in link is not complete. Go back to XSIME and sign in again.'],
  };
  const fail = (refusal) => {
    const known = refusals[refusal && refusal.code];
    $('error').textContent = known ? say(...known) : say('没有成功，请再试一次。', 'That did not work. Try again.');
    show('error');
  };

  let csrf = '';
  const ask = async (path, body) => {
    const answer = await fetch(path, {
      method: body ? 'POST' : 'GET',
      credentials: 'same-origin',
      headers: body ? { 'Content-Type': 'application/json', 'X-RSSD-CSRF': csrf } : {},
      body: body ? JSON.stringify(body) : undefined,
    });
    const read = await answer.json().catch(() => ({}));
    if (!answer.ok) throw read.error || { code: 'http_' + answer.status };
    if (read.csrf) csrf = read.csrf;
    return read;
  };
  // One thing at a time: a second click while the first is on its way does nothing.
  const busy = (work) => async (event) => {
    if (event) event.preventDefault();
    const buttons = [...document.querySelectorAll('button')];
    buttons.forEach((button) => { button.disabled = true; });
    show('error', false);
    try { await work(); } catch (refusal) { fail(refusal); } finally { buttons.forEach((button) => { button.disabled = false; }); }
  };

  // The form that signs in, or registers where the server lets people.
  let registering = false;
  let registration = 'closed';
  const drawForm = (title) => {
    $('enter-title').textContent = registering ? say('注册', 'Register') : title;
    $('submit').textContent = registering ? say('注册', 'Register') : say('登录', 'Sign in');
    $('switch').textContent = registering ? say('已经有账号？登录', 'Have an account? Sign in') : say('还没有账号？注册', 'No account yet? Register');
    $('password').autocomplete = registering ? 'new-password' : 'current-password';
    show('switch', registration !== 'closed');
    show('code-row', registering && registration === 'code');
  };
  const enterForm = (title, then) => {
    drawForm(title);
    $('switch').onclick = () => { registering = !registering; show('error', false); drawForm(title); };
    $('enter').onsubmit = busy(async () => {
      const body = { email: $('email').value, password: $('password').value };
      if (registering) body.code = $('code').value;
      then(await ask(registering ? '/api/account/register' : '/api/account/sign-in', body));
    });
  };

  const pages = {
    async home() {
      $('origin').textContent = location.origin;
    },

    async authorize() {
      const session = await ask('/api/account/session');
      registration = session.registration;
      $('server').textContent = '· ' + session.server;
      const query = new URLSearchParams(location.search);
      const asked = {
        clientId: query.get('client_id') || '', redirectUri: query.get('redirect_uri') || '', codeChallenge: query.get('code_challenge') || '',
        codeChallengeMethod: query.get('code_challenge_method') || '', state: query.get('state') || '',
      };
      const check = await ask('/api/account/authorize/check', asked);
      const allow = async () => {
        const { callback } = await ask('/api/account/authorize', asked);
        show('enter', false); show('allow', false); show('done');
        $('back').href = callback;
        location.href = callback;
      };
      const form = () => {
        show('allow', false); show('enter');
        // Whoever signs in with this very form has just said that the app may come in.
        enterForm(say('登录犀术IME', 'Sign in to XSIME'), allow);
      };
      $('yes').onclick = busy(allow);
      $('other').onclick = busy(async () => { await ask('/api/account/sign-out', {}); form(); });
      if (check.signedIn) { $('who').textContent = check.account.email; show('enter', false); show('allow'); } else form();
    },

    async account() {
      const session = await ask('/api/account/session');
      registration = session.registration;
      $('server').textContent = '· ' + session.server;
      const draw = (state) => {
        show('enter', !state.signedIn); show('signed-in', state.signedIn);
        if (state.signedIn) $('who').textContent = state.account.email;
      };
      enterForm(say('登录', 'Sign in'), draw);
      $('change').onsubmit = busy(async () => {
        await ask('/api/account/password', { current: $('current').value, password: $('new').value });
        $('current').value = ''; $('new').value = ''; show('changed');
      });
      $('leave').onclick = busy(async () => draw(await ask('/api/account/sign-out', {})));
      $('delete').onsubmit = busy(async () => {
        // Said when it is asked for, not as a standing line on the page.
        if (!confirm(say('账号、它的设备和这台服务器上为它保存的东西都会删除，不能恢复。设备上的词库和设置不受影响。\n\n确定注销这个账号？',
          'The account, its devices and everything this server keeps for it are deleted for good. Dictionaries and settings on the devices stay.\n\nDelete this account?'))) return;
        await ask('/api/account/delete', { password: $('confirm').value });
        show('signed-in', false); show('deleted');
      });
      draw(session);
    },

    async privacy() {},
  };

  pages[document.body.dataset.page]().catch(fail).finally(() => show('content'));
})();
