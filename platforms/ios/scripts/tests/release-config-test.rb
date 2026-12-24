require 'minitest/autorun'
require 'tmpdir'
require 'fileutils'
require 'json'
require_relative '../release-config'
class ReleaseConfigTest < Minitest::Test
  def test_ios_hotfix_uses_its_own_version_without_changing_desktop_baseline
    Dir.mktmpdir do |dir|
      root = File.join(dir, 'platforms/ios'); FileUtils.mkdir_p(root)
      File.write(File.join(dir, 'VERSION'), "1.1.8\n")
      path = File.join(root, 'project.yml')
      File.write(path, "settings:\n  base:\n    MARKETING_VERSION: '1.1.9'\n")
      assert_equal '1.1.9', RimesRelease.require_ios_target('1.1.9', root)
      assert_raises(RuntimeError) { RimesRelease.require_ios_target('1.1.8', root) }
      %w[1.1.7 1.2.0 1.0.9 2.1.9 1.1.9-preview.1].each do |version|
        File.write(path, "settings:\n  base:\n    MARKETING_VERSION: '#{version}'\n")
        assert_raises(RuntimeError) { RimesRelease.require_ios_target(version, root) }
      end
    end
  end
  def test_release_target_drift_fails_before_signing
    Dir.mktmpdir do |dir|
      path = File.join(dir, 'VERSION')
      File.write(path, "1.0.0\n")
      assert_equal '1.0.0', RimesRelease.require_target('1.0.0', path)
      assert_raises(RuntimeError) { RimesRelease.require_target('0.1.0', path) }
      File.write(path, "1.0.0-preview.1\n")
      assert_raises(RuntimeError) { RimesRelease.require_target('1.0.0-preview.1', path) }
    end
  end
  def test_only_stable_ios_tags_release
    assert_equal '1.2.3', RimesRelease.version('ios-v1.2.3')
    %w[v1.2.3 ios-v1.2 ios-v01.2.3 ios-v1.2.3-beta ios-v1.2.3/evil].each do |tag|
      assert_raises(RuntimeError) { RimesRelease.version(tag) }
    end
  end
  def test_build_counter_and_retry_are_distinct
    assert_equal '101.1.0', RimesRelease.build_number({'GITHUB_RUN_NUMBER'=>'1'})
    assert_equal '101.2.0', RimesRelease.build_number({'GITHUB_RUN_NUMBER'=>'1','GITHUB_RUN_ATTEMPT'=>'2'})
    assert_raises(RuntimeError) { RimesRelease.build_number({'GITHUB_RUN_NUMBER'=>'9900'}) }
  end
  def test_missing_or_incomplete_notes_fail_before_upload
    Dir.mktmpdir do |root|
      dir=File.join(root,'AppStore/release-notes'); FileUtils.mkdir_p(dir)
      assert_raises(Errno::ENOENT) { RimesRelease.notes(root,'1.0.0') }
      path=File.join(dir,'1.0.0.json'); File.write(path,JSON.generate({'en-US'=>'Fix'}))
      assert_raises(RuntimeError) { RimesRelease.notes(root,'1.0.0') }
      notes={'en-US'=>'Fix','zh-Hans'=>'修复','zh-Hant'=>'修復'};File.write(path,JSON.generate(notes))
      assert_equal notes,RimesRelease.notes(root,'1.0.0')
    end
  end

  def test_store_descriptions_and_review_notes_are_required_before_submission
    Dir.mktmpdir do |root|
      %w[en-US zh-Hans zh-Hant].each do |locale|
        dir = File.join(root, 'AppStore/metadata', locale)
        FileUtils.mkdir_p(dir)
        File.write(File.join(dir, 'description.txt'), "Description #{locale}\n")
      end
      review = File.join(root, 'AppStore/review-notes.txt')
      File.write(review, "Review instructions\n")
      assert_equal 'Description zh-Hans', RimesRelease.store_descriptions(root)['zh-Hans']
      assert_equal 'Review instructions', RimesRelease.review_notes(root)
      description = File.join(root, 'AppStore/metadata/en-US/description.txt')
      File.write(description, " \n")
      assert_raises(RuntimeError) { RimesRelease.store_descriptions(root) }
      File.write(description, 'x' * 4001)
      assert_raises(RuntimeError) { RimesRelease.store_descriptions(root) }
      File.write(review, " \n")
      assert_raises(RuntimeError) { RimesRelease.review_notes(root) }
    end
  end

  def test_testflight_notes_and_groups_are_checked_before_upload
    Dir.mktmpdir do |root|
      dir = File.join(root, 'AppStore/testflight')
      FileUtils.mkdir_p(dir)
      path = File.join(dir, 'what-to-test.json')
      assert_raises(Errno::ENOENT) { RimesRelease.beta_notes(root) }
      notes = {'en-US'=>'Try the account','zh-Hans'=>'试账号','zh-Hant'=>'試帳號'}
      File.write(path, JSON.generate(notes.merge('fr-FR'=>'extra')))
      assert_equal notes, RimesRelease.beta_notes(root)
      File.write(path, JSON.generate(notes.merge('zh-Hant'=>' ')))
      assert_raises(RuntimeError) { RimesRelease.beta_notes(root) }
    end
    # The repository's own notes are valid.
    assert_equal %w[en-US zh-Hans zh-Hant], RimesRelease.beta_notes(File.expand_path('../..', __dir__)).keys.sort
    assert_equal ['External testers', '朋友'], RimesRelease.beta_groups(' External testers ,朋友,External testers')
    ['', ' , ', "bad\nname", 'x' * 101].each { |value| assert_raises(RuntimeError) { RimesRelease.beta_groups(value) } }
  end

  # A target added to the project without its own profile would only fail once
  # the store build is being signed.
  def test_every_shipped_target_is_signed_with_its_own_profile
    require 'yaml'
    ios = File.expand_path('../..', __dir__)
    shipped = YAML.safe_load(File.read(File.join(ios, 'project.yml')))['targets'].select { |_, target| %w[application app-extension].include?(target['type']) }
    bundles = shipped.transform_values { |target| target.dig('settings', 'base', 'PRODUCT_BUNDLE_IDENTIFIER') }
    assert_equal bundles, RimesRelease::PROFILES.transform_values { |_, suffix| "org.scholay.rimes.ios#{suffix}" }
    assert_empty RimesRelease::PROFILES.values.map(&:first) - RimesRelease::SECRETS
    %w[ios-release.yml ios-testflight.yml].each do |name|
      workflow = File.read(File.join(ios, '../../.github/workflows', name))
      # Once for the check before the build, once for signing.
      RimesRelease::SECRETS.each { |secret| assert_equal 2, workflow.scan("#{secret}: ${{ secrets.#{secret} }}").length, "#{name}: #{secret}" }
    end
  end

  def test_testflight_tags_never_parse_as_store_releases
    assert_equal '1.2.2', RimesRelease.beta_version('ios-v1.2.2-beta.1')
    assert_equal '10.0.3', RimesRelease.beta_version('ios-v10.0.3-beta.12')
    ['ios-v1.2.2', 'ios-v1.2.2-beta.0', 'ios-v1.2.2-beta.', 'ios-v1.2-beta.1', 'v1.2.2-beta.1', 'ios-v1.2.2-rc.1'].each do |tag|
      assert_raises(RuntimeError) { RimesRelease.beta_version(tag) }
    end
    assert_raises(RuntimeError) { RimesRelease.version('ios-v1.2.2-beta.1') }
  end
end
