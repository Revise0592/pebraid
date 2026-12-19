// Clay settings page shown from the Pebble phone app (gear icon).
module.exports = [
  {
    type: 'heading',
    defaultValue: 'Unraid'
  },
  {
    type: 'text',
    defaultValue: 'Enter your server address and an Unraid API key ' +
      '(Settings > Management Access > API Keys). The key stays on your phone.'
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
        attributes: {
          placeholder: 'http://192.168.1.10',
          type: 'url'
        }
      },
      {
        type: 'input',
        messageKey: 'API_KEY',
        label: 'API key',
        attributes: {
          placeholder: 'Paste API key',
          type: 'text'
        }
      }
    ]
  },
  {
    type: 'submit',
    defaultValue: 'Save'
  }
];