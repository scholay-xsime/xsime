# No credentials or network access: shared by CI, Fastlane and unit tests.
module RimesRelease
  SECRETS = %w[ASC_KEY_ID ASC_ISSUER_ID ASC_PRIVATE_KEY_BASE64 IOS_DISTRIBUTION_P12_BASE64 IOS_DISTRIBUTION_P12_PASSWORD IOS_APP_PROFILE_BASE64 IOS_KEYBOARD_PROFILE_BASE64 IOS_WATCH_PROFILE_BASE64].freeze
  # Every target the store build signs: the Secret with its App Store profile
  # and what follows the app's bundle identifier.
  PROFILES = {
    'RIMES' => ['IOS_APP_PROFILE_BASE64', ''],
    'RIMESKeyboard' => ['IOS_KEYBOARD_PROFILE_BASE64', '.keyboard'],
    'XSIMEWatch' => ['IOS_WATCH_PROFILE_BASE64', '.watchkitapp']
  }.freeze
  def self.version(tag)
    match = /\Aios-v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)\z/.match(tag.to_s)
    raise 'Expected release tag ios-vMAJOR.MINOR.PATCH' unless match
    match.captures.join('.')
  end
  # ios-vX.Y.Z-beta.N: a TestFlight-only build of X.Y.Z; never reaches App Review.
  def self.beta_version(tag)
    match = /\Aios-v((?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*))-beta\.([1-9]\d{0,2})\z/.match(tag.to_s)
    raise 'Expected TestFlight tag ios-vMAJOR.MINOR.PATCH-beta.N' unless match
    match[1]
  end
  def self.require_target(version, path)
    target = File.read(path).strip
    raise 'Release tag must match the numeric VERSION product target' unless /\A(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)\z/.match?(target) && target == version
    target
  end
  def self.require_ios_target(version, root)
    require 'yaml'
    target = YAML.safe_load(File.read(File.join(root, 'project.yml'))).dig('settings', 'base', 'MARKETING_VERSION')
    baseline = File.read(File.join(root, '../../VERSION')).strip
    pattern = /\A(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)\z/
    raise 'Invalid iOS or product version' unless target.is_a?(String) && pattern.match?(target) && pattern.match?(baseline)
    actual, minimum = [target, baseline].map { |v| v.split('.').map(&:to_i) }
    raise 'iOS release must stay on the product major/minor line without patch rollback' unless actual[0,2] == minimum[0,2] && actual[2] >= minimum[2]
    raise 'Release tag must match iOS MARKETING_VERSION' unless version == target
    target
  end
  def self.build_number(env)
    major = Integer(env.fetch('GITHUB_RUN_NUMBER')) + 100
    attempt = Integer(env.fetch('GITHUB_RUN_ATTEMPT', '1'))
    raise 'Build counter outside Apple format' unless (101..9999).cover?(major) && (1..99).cover?(attempt)
    "#{major}.#{attempt}.0"
  end

  def self.notes(root, version)
    require 'json'
    path = File.join(root, 'AppStore', 'release-notes', "#{version}.json")
    notes = JSON.parse(File.read(path))
    raise 'Supply nonempty release notes in en-US, zh-Hans and zh-Hant' unless %w[en-US zh-Hans zh-Hant].all? { |l| notes[l].is_a?(String) && !notes[l].strip.empty? && notes[l].length <= 4000 }
    notes
  end

  def self.store_descriptions(root)
    %w[en-US zh-Hans zh-Hant].to_h do |locale|
      path = File.join(root, 'AppStore', 'metadata', locale, 'description.txt')
      description = File.read(path, encoding: 'UTF-8').strip
      raise "Invalid App Store description for #{locale}" if description.empty? || description.length > 4000
      [locale, description]
    end
  end

  # What TestFlight testers are asked to try, in the three store languages.
  def self.beta_notes(root)
    require 'json'
    notes = JSON.parse(File.read(File.join(root, 'AppStore', 'testflight', 'what-to-test.json'), encoding: 'UTF-8'))
    raise 'Supply nonempty TestFlight notes in en-US, zh-Hans and zh-Hant' unless %w[en-US zh-Hans zh-Hant].all? { |l| notes[l].is_a?(String) && !notes[l].strip.empty? && notes[l].length <= 4000 }
    notes.slice('en-US', 'zh-Hans', 'zh-Hant')
  end

  # External TestFlight group names, comma-separated, as App Store Connect shows them.
  def self.beta_groups(value)
    groups = value.to_s.split(',').map(&:strip).reject(&:empty?).uniq
    raise 'Name at least one external TestFlight group' if groups.empty?
    raise 'Invalid TestFlight group name' unless groups.all? { |g| g.length <= 100 && !/[\x00-\x1f]/.match?(g) }
    groups
  end

  def self.review_notes(root)
    notes = File.read(File.join(root, 'AppStore', 'review-notes.txt'), encoding: 'UTF-8').strip
    raise 'Invalid App Store review notes' if notes.empty? || notes.length > 4000
    notes
  end
end
