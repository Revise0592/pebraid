// Clay settings page shown from the Pebble phone app (gear icon).
module.exports = [
  {
    type: 'heading',
    defaultValue: 'WatchRAID'
  },
  {
    type: 'text',
    defaultValue: 'Connect WatchRAID to your Unraid server. Your phone talks to the server directly, ' +
      'so it needs to be on the same network or a VPN. The API key stays on your phone.'
  },
  {
    type: 'section',
    items: [
      {
        type: 'heading',
        defaultValue: 'Server'
      },
      {
        type: 'input',
        messageKey: 'SERVER_URL',
        label: 'Server URL',
        description: 'For example http://192.168.1.10. For HTTPS, use the URL that ' +
          'uses certificate_bundle.pem, under Settings &gt; Management Access in Unraid.',
        attributes: {
          placeholder: 'http://192.168.1.10',
          type: 'url',
          autocapitalize: 'off',
          autocorrect: 'off'
        }
      },
      {
        type: 'input',
        messageKey: 'API_KEY',
        label: 'API key',
        description: 'Create one in Unraid under Settings &gt; Management Access &gt; API Keys. ' +
          'Give it read access, plus Docker and VM control if you want to start and stop them.',
        attributes: {
          placeholder: 'Paste API key',
          type: 'text',
          autocapitalize: 'off',
          autocorrect: 'off'
        }
      }
    ]
  },
  {
    type: 'submit',
    defaultValue: 'Save'
  }
];
